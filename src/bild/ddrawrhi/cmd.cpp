// DDrawRhi's command-list calls, recorded for the render thread (command_stream.h) or made directly.
#include "ddrawrhi/command_stream.h"
#include "ddrawrhi/context.h"

#include <algorithm>
#include <cstring>

namespace DDrawRhi::Context
{
    namespace
    {
        enum class Op : uint8_t
        {
            WriteBuffer,
            WriteTexture,
            CopyTexture,
            CopyToStaging,
            ClearColor,
            ClearDepth,
            SetState,
            Draw,
            DrawIndexed,
            DrawIndexedIndirect,
            PushConstants,
            BeginTimer,
            EndTimer,
            Sample,
        };

        template <class T>
        void put(Bytes& out, const T& value)
        {
            static_assert(std::is_trivially_copyable_v<T>);
            std::memcpy(out.grab(sizeof(T)), &value, sizeof(T));
        }

        void putBytes(Bytes& out, const void* data, size_t bytes)
        {
            std::memcpy(out.grab(bytes), data, bytes);
        }

        // Data of a write: up to this inline, larger data in an allocation of its own (putBlob). One stream of a loading
        // frame writes hundreds of MB of textures; in one piece that needs a block of address space the game's 2 GB
        // rarely has.
        constexpr size_t kInlineData = 64 * 1024;

        // Returns 1 + the index in Stream::blobs.
        uint32_t putBlob(Stream& stream, const void* data, size_t bytes)
        {
            std::unique_ptr<uint8_t[]> blob(new uint8_t[bytes]);
            std::memcpy(blob.get(), data, bytes);
            stream.blobs.push_back(std::move(blob));
            return static_cast<uint32_t>(stream.blobs.size());
        }

        struct Reader
        {
            const uint8_t* p;

            template <class T>
            T get()
            {
                T value;
                std::memcpy(&value, p, sizeof(T));
                p += sizeof(T);
                return value;
            }

            const uint8_t* take(size_t bytes)
            {
                const uint8_t* at = p;
                p += bytes;
                return at;
            }
        };

        struct WriteBufferArgs
        {
            nvrhi::IBuffer* buffer;
            uint64_t offset;
            uint64_t bytes;
            uint32_t blob;      // 0: the data follows inline
        };

        struct WriteTextureArgs
        {
            nvrhi::ITexture* texture;
            uint32_t arraySlice, mipLevel;
            uint64_t rowPitch, bytes;
            uint32_t blob;      // 0: the data follows inline
        };

        struct CopyArgs
        {
            void* dest;
            void* src;
            nvrhi::TextureSlice destSlice, srcSlice;
        };

        struct ClearColorArgs
        {
            nvrhi::ITexture* texture;
            nvrhi::TextureSubresourceSet subresources;
            nvrhi::Color color;
        };

        struct ClearDepthArgs
        {
            nvrhi::ITexture* texture;
            nvrhi::TextureSubresourceSet subresources;
            float depth;
            uint8_t clearDepth, clearStencil, stencil;
        };

        struct StateHead
        {
            nvrhi::IGraphicsPipeline* pipeline;
            nvrhi::IFramebuffer* framebuffer;
            nvrhi::Color blendColor;
            uint8_t stencilRef;
            uint8_t bindings, vertexBuffers, viewports, scissors;
            nvrhi::IBuffer* indexBuffer;
            nvrhi::Format indexFormat;
            uint32_t indexOffset;
            nvrhi::IBuffer* indirect;
        };

        struct VertexBinding
        {
            nvrhi::IBuffer* buffer;
            uint32_t slot;
            uint64_t offset;
        };
    }

    void Stream::clear()
    {
        bytes.clear();
        bytes.trim(16u << 20);
        blobs.clear();
        holds.clear();
        std::fill(std::begin(recent), std::end(recent), nullptr);
        recentNext = 0;
    }

    void Cmd::hold(nvrhi::IResource* resource)
    {
        if (!resource)
        {
            return;
        }
        Stream& s = *m_stream;
        for (const nvrhi::IResource* r : s.recent)
        {
            if (r == resource)
            {
                return;     // held already (the ring, the defaults, a pipeline used by the draws before)
            }
        }
        s.recent[s.recentNext++ & 7] = resource;
        s.holds.emplace_back(resource);
    }

    namespace
    {
        bool g_trackMoved = false;
    }

    void trackMovedTextures(bool on)
    {
        g_trackMoved = on;
    }

    void Cmd::moved(nvrhi::ITexture* texture)
    {
        // Render targets are always asked for again (sample), whatever wrote them.
        if (g_trackMoved && !texture->getDesc().isRenderTarget)
        {
            m_moved.insert(texture);
        }
    }

    void Cmd::sample(nvrhi::ITexture* texture)
    {
        if (!texture->getDesc().isRenderTarget && (m_moved.empty() || !m_moved.erase(texture)))
        {
            return;
        }
        if (m_direct)
        {
            m_direct->setTextureState(texture, nvrhi::AllSubresources, nvrhi::ResourceStates::ShaderResource);
            return;
        }
        hold(texture);
        put(m_stream->bytes, Op::Sample);
        put(m_stream->bytes, texture);
    }

    void Cmd::sampleMoved()
    {
        while (!m_moved.empty())
        {
            sample(const_cast<nvrhi::ITexture*>(*m_moved.begin()));     // takes it out of the set
        }
    }

    void Cmd::writeBuffer(nvrhi::IBuffer* buffer, const void* data, size_t bytes, uint64_t offset)
    {
        if (m_direct)
        {
            m_direct->writeBuffer(buffer, data, bytes, offset);
            return;
        }
        hold(buffer);
        put(m_stream->bytes, Op::WriteBuffer);
        if (bytes <= kInlineData)
        {
            put(m_stream->bytes, WriteBufferArgs{buffer, offset, bytes, 0});
            putBytes(m_stream->bytes, data, bytes);
        }
        else
        {
            put(m_stream->bytes, WriteBufferArgs{buffer, offset, bytes, putBlob(*m_stream, data, bytes)});
        }
    }

    void Cmd::writeTexture(nvrhi::ITexture* texture, uint32_t arraySlice, uint32_t mipLevel, const void* data, size_t rowPitch)
    {
        moved(texture);
        if (m_direct)
        {
            m_direct->writeTexture(texture, arraySlice, mipLevel, data, rowPitch);
            return;
        }
        // What the call reads: whole block rows, the last one without the pitch's padding.
        const nvrhi::TextureDesc& d = texture->getDesc();
        const nvrhi::FormatInfo& info = nvrhi::getFormatInfo(d.format);
        const uint32_t w = std::max(1u, d.width >> mipLevel), h = std::max(1u, d.height >> mipLevel);
        const uint32_t block = std::max<uint32_t>(1, info.blockSize);
        const size_t rows = (h + block - 1) / block;
        const size_t rowBytes = size_t((w + block - 1) / block) * info.bytesPerBlock;
        const size_t bytes = (rows - 1) * rowPitch + std::min(rowBytes, rowPitch);
        hold(texture);
        put(m_stream->bytes, Op::WriteTexture);
        if (bytes <= kInlineData)
        {
            put(m_stream->bytes, WriteTextureArgs{texture, arraySlice, mipLevel, rowPitch, bytes, 0});
            putBytes(m_stream->bytes, data, bytes);
        }
        else
        {
            put(m_stream->bytes, WriteTextureArgs{texture, arraySlice, mipLevel, rowPitch, bytes, putBlob(*m_stream, data, bytes)});
        }
    }

    void Cmd::copyTexture(nvrhi::ITexture* dest, const nvrhi::TextureSlice& destSlice, nvrhi::ITexture* src, const nvrhi::TextureSlice& srcSlice)
    {
        moved(dest);
        moved(src);
        if (m_direct)
        {
            m_direct->copyTexture(dest, destSlice, src, srcSlice);
            return;
        }
        hold(dest);
        hold(src);
        put(m_stream->bytes, Op::CopyTexture);
        put(m_stream->bytes, CopyArgs{dest, src, destSlice, srcSlice});
    }

    void Cmd::copyTexture(nvrhi::IStagingTexture* dest, const nvrhi::TextureSlice& destSlice, nvrhi::ITexture* src, const nvrhi::TextureSlice& srcSlice)
    {
        moved(src);
        if (m_direct)
        {
            m_direct->copyTexture(dest, destSlice, src, srcSlice);
            return;
        }
        hold(dest);
        hold(src);
        put(m_stream->bytes, Op::CopyToStaging);
        put(m_stream->bytes, CopyArgs{dest, src, destSlice, srcSlice});
    }

    void Cmd::clearTextureFloat(nvrhi::ITexture* texture, nvrhi::TextureSubresourceSet subresources, const nvrhi::Color& color)
    {
        moved(texture);
        if (m_direct)
        {
            m_direct->clearTextureFloat(texture, subresources, color);
            return;
        }
        hold(texture);
        put(m_stream->bytes, Op::ClearColor);
        put(m_stream->bytes, ClearColorArgs{texture, subresources, color});
    }

    void Cmd::clearDepthStencilTexture(nvrhi::ITexture* texture, nvrhi::TextureSubresourceSet subresources, bool clearDepth,
        float depth, bool clearStencil, uint8_t stencil)
    {
        if (m_direct)
        {
            m_direct->clearDepthStencilTexture(texture, subresources, clearDepth, depth, clearStencil, stencil);
            return;
        }
        hold(texture);
        put(m_stream->bytes, Op::ClearDepth);
        put(m_stream->bytes, ClearDepthArgs{texture, subresources, depth, clearDepth, clearStencil, stencil});
    }

    void Cmd::setGraphicsState(const nvrhi::GraphicsState& state)
    {
        if (m_direct)
        {
            m_direct->setGraphicsState(state);
            return;
        }
        Bytes& out = m_stream->bytes;
        hold(state.pipeline);
        hold(state.framebuffer);
        hold(state.indexBuffer.buffer);
        StateHead head = {};
        head.pipeline = state.pipeline;
        head.framebuffer = state.framebuffer;
        head.blendColor = state.blendConstantColor;
        head.stencilRef = state.dynamicStencilRefValue;
        head.bindings = static_cast<uint8_t>(state.bindings.size());
        head.vertexBuffers = static_cast<uint8_t>(state.vertexBuffers.size());
        head.viewports = static_cast<uint8_t>(state.viewport.viewports.size());
        head.scissors = static_cast<uint8_t>(state.viewport.scissorRects.size());
        head.indexBuffer = state.indexBuffer.buffer;
        head.indexFormat = state.indexBuffer.format;
        head.indexOffset = state.indexBuffer.offset;
        head.indirect = state.indirectParams;
        hold(state.indirectParams);
        put(out, Op::SetState);
        put(out, head);
        for (nvrhi::IBindingSet* set : state.bindings)
        {
            hold(set);
            put(out, set);
        }
        for (const nvrhi::VertexBufferBinding& vb : state.vertexBuffers)
        {
            hold(vb.buffer);
            put(out, VertexBinding{vb.buffer, vb.slot, vb.offset});
        }
        for (const nvrhi::Viewport& v : state.viewport.viewports)
        {
            put(out, v);
        }
        for (const nvrhi::Rect& r : state.viewport.scissorRects)
        {
            put(out, r);
        }
    }

    void Cmd::draw(const nvrhi::DrawArguments& args)
    {
        if (m_direct)
        {
            m_direct->draw(args);
            return;
        }
        put(m_stream->bytes, Op::Draw);
        put(m_stream->bytes, args);
    }

    void Cmd::drawIndexed(const nvrhi::DrawArguments& args)
    {
        if (m_direct)
        {
            m_direct->drawIndexed(args);
            return;
        }
        put(m_stream->bytes, Op::DrawIndexed);
        put(m_stream->bytes, args);
    }

    void Cmd::drawIndexedIndirect(uint32_t offsetBytes, uint32_t drawCount)
    {
        if (m_direct)
        {
            m_direct->drawIndexedIndirect(offsetBytes, drawCount);
            return;
        }
        put(m_stream->bytes, Op::DrawIndexedIndirect);
        put(m_stream->bytes, offsetBytes);
        put(m_stream->bytes, drawCount);
    }

    void Cmd::setPushConstants(const void* data, size_t bytes)
    {
        if (m_direct)
        {
            m_direct->setPushConstants(data, bytes);
            return;
        }
        put(m_stream->bytes, Op::PushConstants);
        put(m_stream->bytes, static_cast<uint64_t>(bytes));
        putBytes(m_stream->bytes, data, bytes);
    }

    void Cmd::beginTimerQuery(nvrhi::ITimerQuery* query)
    {
        if (m_direct)
        {
            m_direct->beginTimerQuery(query);
            return;
        }
        hold(query);
        put(m_stream->bytes, Op::BeginTimer);
        put(m_stream->bytes, query);
    }

    void Cmd::endTimerQuery(nvrhi::ITimerQuery* query)
    {
        if (m_direct)
        {
            m_direct->endTimerQuery(query);
            return;
        }
        hold(query);
        put(m_stream->bytes, Op::EndTimer);
        put(m_stream->bytes, query);
    }

    void replay(const Stream& stream, nvrhi::ICommandList* list, nvrhi::ICommandList* (*split)(nvrhi::ICommandList*))
    {
        Reader in = {stream.bytes.data()};
        const uint8_t* end = in.p + stream.bytes.size();
        nvrhi::GraphicsState state;
        uint32_t draws = 0;
        // Splitting: what the list holds so far, and what a new list must be given again before the next draw.
        constexpr uint64_t kSplitBytes = 16u << 20;
        constexpr uint32_t kSplitCopies = 512;     // AMD takes 1 MB command memory pieces for copies into render targets
        uint64_t listBytes = 0;
        uint32_t listCopies = 0;
        bool haveState = false, stateLost = false;
        const uint8_t* push = nullptr;
        size_t pushBytes = 0;
        const auto upload = [&](uint64_t bytes, uint32_t copies) {
            if (split && (listBytes >= kSplitBytes || listCopies >= kSplitCopies))
            {
                list = split(list);
                ++counters().splits;
                listBytes = 0;
                listCopies = 0;
                stateLost = haveState;
            }
            listBytes += bytes;
            listCopies += copies;
        };
        const auto drawing = [&] {
            if (stateLost)
            {
                stateLost = false;
                list->setGraphicsState(state);
                if (push)
                {
                    list->setPushConstants(push, pushBytes);
                }
            }
        };
        while (in.p < end)
        {
            switch (in.get<Op>())
            {
            case Op::WriteBuffer:
            {
                const auto a = in.get<WriteBufferArgs>();
                upload(a.bytes, 0);
                const uint8_t* data = a.blob ? stream.blobs[a.blob - 1].get() : in.take(static_cast<size_t>(a.bytes));
                list->writeBuffer(a.buffer, data, static_cast<size_t>(a.bytes), a.offset);
                break;
            }
            case Op::WriteTexture:
            {
                const auto a = in.get<WriteTextureArgs>();
                upload(a.bytes, 0);
                const uint8_t* data = a.blob ? stream.blobs[a.blob - 1].get() : in.take(static_cast<size_t>(a.bytes));
                list->writeTexture(a.texture, a.arraySlice, a.mipLevel, data, static_cast<size_t>(a.rowPitch));
                break;
            }
            case Op::CopyTexture:
            {
                const auto a = in.get<CopyArgs>();
                upload(0, 1);
                list->copyTexture(static_cast<nvrhi::ITexture*>(a.dest), a.destSlice, static_cast<nvrhi::ITexture*>(a.src), a.srcSlice);
                break;
            }
            case Op::CopyToStaging:
            {
                const auto a = in.get<CopyArgs>();
                list->copyTexture(static_cast<nvrhi::IStagingTexture*>(a.dest), a.destSlice, static_cast<nvrhi::ITexture*>(a.src), a.srcSlice);
                break;
            }
            case Op::ClearColor:
            {
                const auto a = in.get<ClearColorArgs>();
                list->clearTextureFloat(a.texture, a.subresources, a.color);
                break;
            }
            case Op::ClearDepth:
            {
                const auto a = in.get<ClearDepthArgs>();
                list->clearDepthStencilTexture(a.texture, a.subresources, a.clearDepth != 0, a.depth, a.clearStencil != 0, a.stencil);
                break;
            }
            case Op::SetState:
            {
                const auto head = in.get<StateHead>();
                state.pipeline = head.pipeline;
                state.framebuffer = head.framebuffer;
                state.blendConstantColor = head.blendColor;
                state.dynamicStencilRefValue = head.stencilRef;
                state.indexBuffer.buffer = head.indexBuffer;
                state.indexBuffer.format = head.indexFormat;
                state.indexBuffer.offset = head.indexOffset;
                state.indirectParams = head.indirect;
                state.bindings.resize(0);
                for (uint8_t i = 0; i < head.bindings; ++i)
                {
                    state.bindings.push_back(in.get<nvrhi::IBindingSet*>());
                }
                state.vertexBuffers.resize(0);
                for (uint8_t i = 0; i < head.vertexBuffers; ++i)
                {
                    const auto vb = in.get<VertexBinding>();
                    state.vertexBuffers.push_back(nvrhi::VertexBufferBinding().setBuffer(vb.buffer).setSlot(vb.slot).setOffset(vb.offset));
                }
                state.viewport.viewports.resize(0);
                for (uint8_t i = 0; i < head.viewports; ++i)
                {
                    state.viewport.viewports.push_back(in.get<nvrhi::Viewport>());
                }
                state.viewport.scissorRects.resize(0);
                for (uint8_t i = 0; i < head.scissors; ++i)
                {
                    state.viewport.scissorRects.push_back(in.get<nvrhi::Rect>());
                }
                list->setGraphicsState(state);
                haveState = true;
                stateLost = false;
                push = nullptr;
                break;
            }
            case Op::Draw:
                ++draws;
                drawing();
                list->draw(in.get<nvrhi::DrawArguments>());
                break;
            case Op::DrawIndexed:
                ++draws;
                drawing();
                list->drawIndexed(in.get<nvrhi::DrawArguments>());
                break;
            case Op::DrawIndexedIndirect:
            {
                const auto offset = in.get<uint32_t>();
                const auto count = in.get<uint32_t>();
                draws += count;
                drawing();
                list->drawIndexedIndirect(offset, count);
                break;
            }
            case Op::PushConstants:
            {
                const auto bytes = static_cast<size_t>(in.get<uint64_t>());
                drawing();
                push = in.take(bytes);
                pushBytes = bytes;
                list->setPushConstants(push, bytes);
                break;
            }
            case Op::Sample:
                list->setTextureState(in.get<nvrhi::ITexture*>(), nvrhi::AllSubresources, nvrhi::ResourceStates::ShaderResource);
                break;
            case Op::BeginTimer:
                list->beginTimerQuery(in.get<nvrhi::ITimerQuery*>());
                break;
            case Op::EndTimer:
                list->endTimerQuery(in.get<nvrhi::ITimerQuery*>());
                break;
            }
        }
        counters().draws += draws;
    }
}
