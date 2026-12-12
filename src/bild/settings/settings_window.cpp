#include "settings_window.h"
#include "config.h"
#include "config/camera.h"
#include "config/controller.h"
#include "config/ddraw.h"
#include "config/debug.h"
#include "config/display.h"
#include "config/launcher.h"
#include "config/net.h"
#include "config/render.h"
#include "config/game.h"
#include "config/screenshot.h"
#include "config/ui.h"
#include "log.h"
#include "form.h"

#include <algorithm>
#include <array>
#include <cmath>
#include <initializer_list>
#include <string>
#include <vector>

namespace
{
    using Ui::Choice;
    using Ui::Form;

    std::string ascii(const std::wstring& s)
    {
        std::string out;
        for (wchar_t c : s)
        {
            out += c < 0x80 ? static_cast<char>(c) : '?';
        }
        return out;
    }

    std::wstring widen(const std::string& s)
    {
        return {s.begin(), s.end()};
    }

    // `numbers` with `value` among them (a value set in the ini that is not one of the presets), ascending.
    std::vector<int> withValue(std::vector<int> numbers, int value)
    {
        if (std::find(numbers.begin(), numbers.end(), value) == numbers.end())
        {
            numbers.push_back(value);
            std::sort(numbers.begin(), numbers.end());
        }
        return numbers;
    }

    // The zoom steps as the ini writes them (a comma-separated list of factors).
    std::wstring zoomStepsText()
    {
        std::wstring text;
        for (float step : Config::camera.steps)
        {
            text += (text.empty() ? L"" : L", ") + Fmt::format(L"{}", step);
        }
        return text;
    }

    bool controllerOn(const Form& f)
    {
        return f.on(L"Controller", L"Enabled");
    }

    // The ini's own MediaFoundation value: Config::ddraw has it forced on with Backend=d3d9.
    bool iniMediaFoundation(const std::wstring& ini)
    {
        wchar_t buf[16] = {};
        GetPrivateProfileStringW(L"DDraw", L"MediaFoundation", L"1", buf, static_cast<DWORD>(std::size(buf)), ini.c_str());
        for (const wchar_t* no : {L"0", L"false", L"no", L"off"})
        {
            if (_wcsicmp(buf, no) == 0)
            {
                return false;
            }
        }
        return true;
    }

    int displayRefresh()
    {
        DEVMODEW mode = {};
        mode.dmSize = sizeof(mode);
        return EnumDisplaySettingsW(nullptr, ENUM_CURRENT_SETTINGS, &mode) && mode.dmDisplayFrequency > 1
            ? static_cast<int>(mode.dmDisplayFrequency) : 0;
    }

    // "W,H" for [Display] Width,Height: the primary display's modes the UI fits into, largest first; "0,0" = desktop.
    std::vector<Choice> resolutions()
    {
        std::vector<std::pair<int, int>> sizes{{1024, 768}};
        DEVMODEW mode = {};
        mode.dmSize = sizeof(mode);
        for (DWORD i = 0; EnumDisplaySettingsW(nullptr, i, &mode); ++i)
        {
            if (mode.dmPelsWidth >= 1024 && mode.dmPelsHeight >= 768)
            {
                sizes.emplace_back(mode.dmPelsWidth, mode.dmPelsHeight);
            }
        }
        std::ranges::sort(sizes, std::greater{});
        sizes.erase(std::unique(sizes.begin(), sizes.end()), sizes.end());
        std::vector<Choice> choices{
            {Fmt::format(L"Desktop ({} x {})", GetSystemMetrics(SM_CXSCREEN), GetSystemMetrics(SM_CYSCREEN)), L"0,0"}};
        for (const auto [w, h] : sizes)
        {
            choices.push_back({Fmt::format(L"{} x {}{}", w, h, w == 1024 && h == 768 ? L" (original)" : L""), Fmt::format(L"{},{}", w, h)});
        }
        return choices;
    }

    std::wstring resolution()
    {
        return Config::display.width > 0 && Config::display.height > 0 ? Fmt::format(L"{},{}", Config::display.width, Config::display.height) : L"0,0";
    }

    // Percent in the list, the ini's factor as the value.
    std::vector<Choice> uiScales()
    {
        std::vector<Choice> choices{{L"Fit to the screen height", L"0"}};
        for (int percent : {100, 125, 150, 175, 200, 250, 300})
        {
            choices.push_back({percent == 100 ? std::wstring(L"100 % (native pixels)") : Fmt::format(L"{} %", percent),
                Fmt::format(L"{}", percent / 100.0)});
        }
        return choices;
    }

    // A zoom factor in percent in the list, the ini's factor as the value.
    std::vector<Choice> zoomChoices(std::initializer_list<double> values, float original)
    {
        std::vector<Choice> choices;
        for (double v : values)
        {
            choices.push_back({Fmt::format(L"{} %{}", static_cast<int>(std::lround(v * 100.0)),
                                           std::abs(v - original) < 1e-6 ? L" (original)" : L""),
                Fmt::format(L"{}", static_cast<float>(v))});
        }
        return choices;
    }

    std::wstring fps(int n)
    {
        return n ? Fmt::format(L"{} fps", n) : L"Off";
    }

    struct HudWindow
    {
        const wchar_t* key;
        const wchar_t* label;
        Config::Ui::Position Config::Ui::*position;
        const wchar_t* tip = L"";
    };

    constexpr HudWindow kHudWindows[] = {
        {L"Taskbar", L"Taskbar", &Config::Ui::taskbar},
        {L"Chat", L"Chat", &Config::Ui::chat},
        {L"Inventory", L"Inventory", &Config::Ui::inventory},
        {L"Stats", L"Stats", &Config::Ui::stats},
        {L"Equipment", L"Equipment", &Config::Ui::equipment},
        {L"Minimap", L"Minimap", &Config::Ui::minimap},
        {L"Portraits", L"Party portraits", &Config::Ui::portraits, L"Party portraits (multiplayer)."},
        {L"Shops", L"Shops and chests", &Config::Ui::shops, L"Blacksmith, merchant, combat art master, chest, cube and trade windows."},
    };

    bool d3d9(const Form& f)
    {
        return f.value(L"DDraw", L"Backend") == L"d3d9";
    }

    bool nvrhi(const Form& f)
    {
        return f.value(L"DDraw", L"Backend") == L"nvrhi";
    }

    // One of SacredBild's own renderers (Direct3D 9 or NVRHI), not the chain-loaded ddraw.
    bool own(const Form& f)
    {
        return d3d9(f) || nvrhi(f);
    }

    bool batching(const Form& f)
    {
        return f.on(L"Render", L"Batch");
    }

    // The window, top to bottom. Each control names the ini key it edits and its current value.
    void declare(Form& ui, const std::wstring& ini)
    {
        ui.page(L"General");
        ui.group(L"Display");
        ui.combo(L"Resolution:", {L"Display", L"Width,Height"}, resolutions(), resolution())
            .tip(L"The resolution the game renders at. Desktop = the screen's resolution; a smaller one plays in a "
                 L"window. 1024 x 768 runs the original game without patches.");
        ui.combo(L"Window frame:", {L"Display", L"Borderless"},
              {{L"Automatic", L"auto"}, {L"Borderless", L"1"}, {L"Window frame", L"0"}},
              Config::display.frame == Config::Display::Frame::Auto ? L"auto" : Config::display.frame == Config::Display::Frame::Never ? L"1" : L"0")
            .tip(L"Automatic: a frame with a title bar (to move the window) when the window is smaller than the screen, "
                 L"none when it fills the screen.\nBorderless: never a frame.\nWindow frame: always a frame.\n"
                 L"The area inside the frame has the chosen resolution either way.");
        ui.combo(L"Fullscreen:", {L"Display", L"Fullscreen"},
              {{L"Off", L"0"}, {L"Fit (black bars)", L"1"}, {L"Stretch", L"2"}},
              Config::display.fullscreen == Config::Display::Fullscreen::Fit ? L"1" : Config::display.fullscreen == Config::Display::Fullscreen::Stretch ? L"2" : L"0")
            .tip(L"Covers the whole screen at any resolution: the game keeps the resolution chosen above and the picture is "
                 L"scaled up to the screen. Fit keeps the picture's proportions (black bars where the screen is wider or "
                 L"taller), Stretch fills the screen.\n"
                 L"Overrides the window frame setting.");
        ui.check(L"Resizable window (with a frame)", {L"Display", L"Resizable"}, Config::display.resizable)
            .enabledIf([](const Form& f) { return f.value(L"Display", L"Borderless") != L"1" && f.value(L"Display", L"Fullscreen") == L"0"; })
            .tip(L"A window with a frame can be resized and maximized. The game keeps its resolution: the picture is "
                 L"stretched to the window, which keeps the picture's proportions.");
        const int refresh = displayRefresh();
        std::vector<int> limits{0, 30, 60, 75, 90, 120, 144, 165, 240};
        if (refresh)
        {
            limits.push_back(refresh);
        }
        ui.combo(L"Frame limit:", {L"Display", L"FpsLimit"}, limits, std::max(Config::display.fpsLimit, 0),
              [&](int n) {
                  return n == 60     ? Fmt::format(L"60 fps (original{})", n == refresh ? L", display refresh" : L"")
                      : n == refresh ? Fmt::format(L"{} fps (display refresh)", n)
                                     : fps(n);
              })
            .tip(L"The game's own frame limit in game (it uses 60), e.g. 144 for a 144 Hz display. The menus are unchanged.");
        ui.check(L"Wait for the display's refresh (VSync)", {L"Display", L"VSync"}, Config::display.vsync)
            .enabledIf(own)
            .tip(L"Show each frame on the display's refresh (no tearing). Off: show frames right away. "
                 L"Needs one of SacredBild's renderers.");
        ui.check(L"Keep the mouse inside the game window", {L"Display", L"ClipCursor"}, Config::display.clipCursor)
            .tip(L"Keep the mouse inside the game window while it is in the foreground (multiple monitors, a smaller "
                 L"window on a wide screen). Hold Alt to move the mouse out of the window.");

        ui.group(L"Camera");
        ui.combo(L"Zoom:", {L"Camera", L"Zoom"},
              {{L"Smooth", L"Smooth"}, {L"Steps", L"Steps"}, {L"Original (3 steps)", L"Original"}},
              Config::camera.zoom == Config::Camera::Zoom::Smooth  ? L"Smooth"
                  : Config::camera.zoom == Config::Camera::Zoom::Steps ? L"Steps" : L"Original")
            .tip(L"Smooth: any zoom between the limits, with a slight easing; numpad + / -, the controller's zoom buttons "
                 L"and the mouse wheel (the right stick) zoom.\nSteps: one step per press, from the list in the ini "
                 L"([Camera] ZoomSteps).\nOriginal: the game's own three steps.");
        ui.combo(L"Original steps' distance:", {L"Camera", L"OriginalScale"},
              {{L"By the screen height", L"0"}, {L"50 %", L"0.5"}, {L"75 %", L"0.75"}, {L"100 % (the game's own)", L"1"}},
              Config::camera.originalScale > 0.0f ? Fmt::format(L"{}", Config::camera.originalScale) : L"0")
            .enabledIf([](const Form& f) { return f.value(L"Camera", L"Zoom") == L"Original"; })
            .tip(L"With 'Original': the game's three steps show more of the world the higher the resolution. They become "
                 L"0.5, 1 and 2 times this. By the screen height = 100 % up to 1080p, 50 % at 4k.");
        ui.combo(L"Closest zoom:", {L"Camera", L"ZoomMin"}, zoomChoices({0.25, 0.3, 0.35, 0.4, 0.5, 0.6, 0.75}, 0.5f),
              Fmt::format(L"{}", Config::camera.zoomMin))
            .enabledIf([](const Form& f) { return f.value(L"Camera", L"Zoom") != L"Original"; })
            .tip(L"How close the camera may come. The original game stops at 50 %; the hero is twice the size there at "
                 L"most. Closer shows fewer tiles at a larger size (it is sharpest at 100 %).");
        ui.combo(L"Farthest zoom:", {L"Camera", L"ZoomMax"}, zoomChoices({1.0, 1.25, 1.5, 2.0, 2.5}, 2.0f),
              Fmt::format(L"{}", Config::camera.zoomMax))
            .enabledIf([](const Form& f) { return f.value(L"Camera", L"Zoom") != L"Original"; })
            .tip(L"How far the camera may go back. The original game's limit is 200 %; far views draw many more tiles.");
        ui.combo(L"Zoom speed:", {L"Camera", L"ZoomSpeed"}, withValue({50, 75, 100, 150, 200, 300}, Config::camera.zoomSpeed),
              Config::camera.zoomSpeed, [](int n) { return n == 100 ? std::wstring(L"100 % (normal)") : Fmt::format(L"{} %", n); })
            .enabledIf([](const Form& f) { return f.value(L"Camera", L"Zoom") != L"Original"; })
            .tip(L"How fast a held zoom key, a wheel notch and the controller's zoom change the zoom.");
        ui.edit(L"Zoom steps:", {L"Camera", L"ZoomSteps"}, zoomStepsText())
            .enabledIf([](const Form& f) { return f.value(L"Camera", L"Zoom") == L"Steps"; })
            .tip(L"The zooms of 'Steps', separated by commas (0.5 = everything twice as large, 2 = twice the view).");
        ui.check(L"Zoom with the mouse wheel", {L"Camera", L"ZoomWheel"}, Config::camera.zoomWheel)
            .enabledIf([](const Form& f) { return f.value(L"Camera", L"Zoom") != L"Original"; })
            .tip(L"The mouse wheel (the controller's right stick) zooms while the cursor is over the world, not over a "
                 L"window.");

        ui.column();
        ui.group(L"Interface");
        ui.combo(L"UI size:", {L"UI", L"Scale"}, uiScales(), Config::ui.scale > 0.0f ? Fmt::format(L"{}", Config::ui.scale) : L"0")
            .tip(L"The game's 1024 x 768 interface is drawn centered and scaled. Fit = as large as fits the screen "
                 L"height; a percentage = a fixed size (100 % = native pixels), capped at what fits.");
        ui.check(L"Use the UI size in the menus too", {L"UI", L"ScaleMode"}, Config::ui.scaleMenus)
            .values(L"Full", L"InGame")
            .enabledIf([](const Form& f) { return f.value(L"UI", L"Scale") != L"0"; })
            .tip(L"Use the UI size for the menus, the full-screen windows in game (options, save/load, map) and the "
                 L"loading screen too. Off: those always fill the screen height.");
        ui.check(L"Place the HUD windows at the screen edges", {L"UI", L"Anchor"}, Config::ui.anchor)
            .tip(L"In game, place the taskbar, minimap, inventory and the other HUD windows at the screen edges "
                 L"(HUD layout tab). Off: the whole interface stays in the centered 1024 x 768 area.");
        ui.check(L"Smooth UI scaling (bilinear filtering)", {L"UI", L"LinearFilter"}, Config::ui.linearFilter)
            .tip(L"Bilinear filtering for the scaled interface. Off: the game's sharp point sampling.");
        ui.check(L"HD Font", {L"UI", L"NativeFonts"}, Config::ui.nativeFonts)
            .tip(L"Direct3D 9 and NVRHI renderers: every character the game puts into its font textures is drawn again with the "
                 L"same font at the UI size, so text is sharp instead of stretched from 1024 x 768. The layout and "
                 L"line breaks stay the game's.");
        ui.combo(L"Alt label size:", {L"UI", L"LabelScale"},
              {{L"By the screen height", L"0"}, {L"100 % (the game's own)", L"1"}, {L"125 %", L"1.25"}, {L"150 %", L"1.5"},
               {L"200 %", L"2"}, {L"300 %", L"3"}},
              Config::ui.labelScale > 0.0f ? Fmt::format(L"{}", Config::ui.labelScale) : L"0")
            .tip(L"Size of the Alt labels (names of items, NPCs and objects, dialog texts), which the game draws at their "
                 L"1024 x 768 size. By the screen height = 100 % up to 1080p, 200 % at 4k.");
        ui.group(L"Renderer");
        ui.combo(L"DirectDraw:", {L"DDraw", L"Backend"},
              {{L"SacredBild (Direct3D 9)", L"d3d9"}, {L"SacredBild NVRHI (experimental)", L"nvrhi"},
               {L"Chain-loaded ddraw", L"chain"}},
              Config::ddraw.nvrhi ? L"nvrhi" : Config::ddraw.d3d9 ? L"d3d9" : L"chain")
            .tip(L"SacredBild (Direct3D 9): SacredBild runs the game's DirectDraw / Direct3D 7 on Direct3D 9 itself.\n"
                 L"SacredBild NVRHI: SacredBild's new renderer on Direct3D 12 or Vulkan (experimental; falls back to "
                 L"Direct3D 9 where neither works).\n"
                 L"Chain-loaded ddraw: the ddraw.dll set on the Advanced tab (DDrawCompat or another wrapper), else "
                 L"Windows' own.");
        ui.check(L"Animate characters on the GPU", {L"Render", L"GpuSkinning"}, Config::render.gpuSkinning)
            .enabledIf(own)
            .tip(L"Animate (skin) characters and their shadows in a vertex shader instead of on the CPU. "
                 L"Needs one of SacredBild's renderers.");
        ui.check(L"Keep the ground on the GPU", {L"Render", L"GroundMesh"}, Config::render.groundMesh)
            .enabledIf(own)
            .tip(L"Keep the ground's tiles and their blend layers in vertex buffers, built once as they come into view, "
                 L"and draw them in a few calls per frame instead of rebuilding every tile each frame. "
                 L"Needs one of SacredBild's renderers.");
        ui.combo(L"Antialiasing (SMAA):", {L"Render", L"SMAA"},
              {{L"Off", L"Off"}, {L"Low", L"Low"}, {L"Medium", L"Medium"}, {L"High", L"High"}},
              std::array{L"Off", L"Low", L"Medium", L"High"}[std::clamp(Config::render.smaa, 0, 3)])
            .enabledIf(own)
            .tip(L"Smooths jagged edges in the game world with SMAA (the interface stays sharp). Higher presets find more "
                 L"edges and cost a little more GPU time. Needs one of SacredBild's renderers.");

        ui.combo(L"Texture filtering:", {L"Render", L"TextureFilter"},
              {{L"Point (original, sharp)", L"Point"}, {L"Sharp (crisp texels, soft edges)", L"Sharp"},
               {L"Bilinear (smoother when zoomed in)", L"Bilinear"}},
              std::array{L"Point", L"Sharp", L"Bilinear"}[std::clamp(Config::render.textureFilter, 0, 2)])
            .tip(L"How the game world's textures are sampled. Point is the original look: sharp, blocky when zoomed in. "
                 L"Sharp keeps the texels crisp and softens only the edges between them (SacredBild Direct3D 9 renderer; "
                 L"draws it can't do that way stay point sampled). Bilinear smooths the ground and sprites when zoomed in, "
                 L"but can show faint seams or dark fringes where a texture sheet's neighbouring images or colour-keyed "
                 L"edges blend in. The interface follows 'Smooth UI scaling'.");

        ui.page(L"NVRHI", nvrhi);
        ui.group(L"Renderer");
        ui.combo(L"Graphics API:", {L"Render", L"Api"}, {{L"Direct3D 12", L"d3d12"}, {L"Vulkan", L"vulkan"}},
              Config::ddraw.vulkan ? L"vulkan" : L"d3d12")
            .tip(L"The API the NVRHI renderer uses; the other one is tried if this one doesn't start.");
        ui.combo(L"World supersampling:", {L"Render", L"WorldScale"}, {{L"Off", L"1"}, {L"1.5 x", L"1.5"}, {L"2 x", L"2"}},
              Config::render.worldScale >= 2.0f ? L"2" : Config::render.worldScale >= 1.5f ? L"1.5" : L"1")
            .tip(L"Draw the game world at a multiple of the resolution and scale it down before the interface: smoother "
                 L"edges, at the cost of GPU time. Needs the NVRHI renderer.");
        ui.check(L"Bindless textures", {L"Render", L"Bindless"}, Config::render.bindless)
            .tip(L"Textures sit in one table the shaders pick from, so changing a texture binds nothing. Falls back by "
                 L"itself where the GPU can't do it.");
        ui.check(L"Load textures in the background", {L"Render", L"TextureStreaming"}, Config::render.textureStreaming)
            .tip(L"The game's textures load on background threads straight into the GPU, with no copy kept in memory. A "
                 L"texture not loaded yet shows as transparent for a moment. 'Texture memory' still limits what stays "
                 L"loaded.");
        ui.check(L"Smooth the world's pixel art (xBR)", {L"Render", L"SpriteFilter"}, Config::render.spriteFilter)
            .tip(L"Magnify ground tiles and sprites with an edge-directed filter in the manner of xBR: diagonal edges come "
                 L"out smooth instead of in stair steps when zoomed in. Needs the NVRHI renderer.");
        ui.check(L"Mipmaps for sprites", {L"Render", L"SpriteMips"}, Config::render.spriteMips)
            .tip(L"Buildings, trees and props get smaller copies of their images for when the camera is zoomed out, so "
                 L"foliage and fine detail don't sparkle. Off by default: fully zoomed out in places with many "
                 L"different sprites it can cause large lag spikes. Needs the NVRHI renderer.");
        ui.check(L"Pack sprites tightly (less video memory)", {L"Render", L"SpriteArrays"}, Config::render.spriteArrays)
            .enabledIf([](const Form& f) { return f.value(L"Render", L"SpriteMips") == L"1"; })
            .tip(L"With mipmaps for sprites: each sprite piece gets a 64 x 64 slot of its own instead of a bordered cell "
                 L"on a large page, and the images they come from need no copy of their own on the GPU. On a busy save "
                 L"about 150 MB less video memory and 200 MB more free address space for the game. Needs the NVRHI "
                 L"renderer.");
        ui.group(L"Ground");
        const auto groundArrays = [](const Form& f) {
            return f.on(L"Render", L"GroundMesh") && !f.on(L"Render", L"GroundBindless") && f.on(L"Render", L"GroundArrays");
        };
        ui.check(L"Ground textures from the bindless table", {L"Render", L"GroundBindless"}, Config::render.groundBindless)
            .enabledIf([](const Form& f) { return f.on(L"Render", L"GroundMesh") && f.on(L"Render", L"Bindless"); })
            .tip(L"With the ground on the GPU: its tiles pick their textures from the bindless table instead of atlas "
                 L"pages or arrays. Off is faster: on a Radeon 680M the ground took half the GPU time.");
        ui.check(L"Ground textures in texture arrays", {L"Render", L"GroundArrays"}, Config::render.groundArrays)
            .enabledIf([](const Form& f) { return f.on(L"Render", L"GroundMesh") && !f.on(L"Render", L"GroundBindless"); })
            .tip(L"With the ground on the GPU: its textures go into texture arrays, one slice each, instead of large atlas "
                 L"pages: any texture size (texture packs), and they can have mipmaps. Off = atlas pages.");
        ui.check(L"Each ground tile in one pass", {L"Render", L"GroundOnePass"}, Config::render.groundOnePass)
            .enabledIf([](const Form& f) { return f.on(L"Render", L"GroundMesh") && !f.on(L"Render", L"GroundBindless"); })
            .tip(L"With the ground on the GPU: a tile and its blend layers are drawn as one quad whose shader blends them, "
                 L"instead of one more quad per layer. Less to blend into the frame, which integrated GPUs pay for.");
        ui.check(L"Mipmaps for the ground", {L"Render", L"GroundMips"}, Config::render.groundMips)
            .enabledIf(groundArrays)
            .tip(L"The ground's textures get smaller copies for when the camera is zoomed out, so the ground doesn't "
                 L"shimmer or sparkle; zoomed in nothing changes. Off by default: fully zoomed out in places with many "
                 L"different textures it can cause large lag spikes. Needs the NVRHI renderer with the ground on the GPU.");
        ui.combo(L"Ground anisotropic filtering:", {L"Render", L"GroundAnisotropy"}, {1, 2, 4, 8, 16}, Config::render.groundAnisotropy,
              [](int n) { return n == 1 ? std::wstring(L"Off") : std::to_wstring(n) + L" x"; })
            .enabledIf([groundArrays](const Form& f) { return groundArrays(f) && f.on(L"Render", L"GroundMips"); })
            .tip(L"With mipmaps for the ground: keeps the ground sharp in the direction it is shrunk less (the tiles are "
                 L"2:1 diamonds). Higher costs a little GPU time.");
        ui.check(L"Compress ground textures (BC1/BC2)", {L"Render", L"GroundCompression"}, Config::render.groundCompression)
            .enabledIf([groundArrays](const Form& f) { return groundArrays(f) && f.on(L"Render", L"GroundMips"); })
            .tip(L"Compress the ground's textures as they load (BC1, or BC2 where they have soft edges): about 70 MB "
                 L"less video memory on a busy save, slightly lossy colours (not visible in screenshots), about 0.1 s more "
                 L"when an area's ground first loads. Needs mipmaps for the ground and the NVRHI renderer.");
        ui.group(L"Diagnostics");
        ui.check(L"GPU API validation", {L"Debug", L"RhiValidation"}, Config::debug.rhiValidation)
            .tip(L"NVRHI renderer: the Direct3D 12 debug layer or Vulkan's validation layer and NVRHI's own checks, "
                 L"messages in SacredBild.log. Slow; for finding renderer bugs.");
        ui.check(L"Log what the GPU did when it fails", {L"Debug", L"RhiDred"}, Config::debug.rhiDred)
            .enabledIf([](const Form& f) { return f.value(L"Render", L"Api") != L"vulkan"; })
            .tip(L"Direct3D 12: when the GPU device is removed (the game freezes or the screen stops updating), the log "
                 L"gets what the GPU was doing and the memory it faulted on (DRED). Costs a little GPU time.");
        ui.column();
        ui.group(L"Drawing");
        ui.check(L"Draw static objects itself", {L"Render", L"TakeOverStatics"}, Config::render.takeOverStatics)
            .tip(L"Draw the world's buildings, trees, props, water and blob shadows with SacredBild's own code instead "
                 L"of the game's (same picture, merged into few draws).");
        ui.check(L"Merge particles", {L"Render", L"BatchParticles"}, Config::render.batchParticles)
            .tip(L"Draw each particle effect in one call instead of one call per particle.");
        ui.check(L"Merge character pieces into indirect draws", {L"Render", L"BatchSkinned"}, Config::render.batchSkinned)
            .enabledIf([](const Form& f) { return f.on(L"Render", L"Bindless"); })
            .tip(L"With bindless textures: consecutive GPU-animated character pieces that share their state go to the GPU "
                 L"as one indirect draw instead of one draw each.");
        ui.indent();
        ui.check(L"Instance the same piece of all characters", {L"Render", L"InstanceSkinned"}, Config::render.instanceSkinned)
            .enabledIf([](const Form& f) { return f.on(L"Render", L"Bindless") && f.on(L"Render", L"BatchSkinned"); })
            .tip(L"Hold the world's character pieces until the world is drawn and send each piece of all characters that "
                 L"share it as one instanced command. Fewer GPU commands; the draw order is kept by the depth buffer.");
        ui.unindent();
        ui.check(L"Draw only the visible part of sprites", {L"Render", L"TrimSprites"}, Config::render.trimSprites)
            .tip(L"Draw the world's sprites as the outline of their visible texels instead of the whole quad: the same "
                 L"picture with about a third of the sprite pixels. Measured no faster on a Radeon 680M or a 7900 XTX.");
        ui.check(L"Merge consecutive interface draws", {L"Render", L"MergeDraws"}, Config::render.mergeDraws)
            .tip(L"Draw consecutive 2D draws with the same state (the interface's quads) as one.");
        ui.check(L"Sacred Gear UI draws directly", {L"Render", L"GearGfx"}, Config::render.gearGfx)
            .tip(L"Let Sacred Gear's interface draw with SacredBild's renderer directly instead of through Direct3D 7 "
                 L"calls.");
        ui.check(L"Keep compiled shaders between runs", {L"Render", L"PipelineCache"}, Config::render.pipelineCache)
            .tip(L"Keep the GPU pipelines in SacredBild-pipelines-d3d12.bin / -vulkan.bin next to the game, so they are "
                 L"not compiled again at the next start. Remade when SacredBild, the GPU or its driver change.");
        ui.check(L"Shared texture memory", {L"Render", L"PlacedResources"}, Config::render.placedResources)
            .tip(L"Place textures and vertex buffers in shared memory blocks (D3D12 / Vulkan Memory Allocator) instead of "
                 L"each getting memory of its own: making one takes ~0.05 ms instead of ~0.4 ms.");
        ui.check(L"Record GPU calls on a second thread", {L"Render", L"AsyncRecording"}, Config::render.asyncRecording)
            .tip(L"NVRHI renderer: the game's threads only note down their draws, copies and clears; the render thread makes "
                 L"the actual GPU calls. Takes the driver's work off the thread that also runs the game: faster, most on "
                 L"slow CPUs and integrated GPUs. Off = the game's thread makes the calls itself.");
        ui.check(L"Show the frame without copying it", {L"Render", L"DirectPresent"}, Config::render.directPresent)
            .tip(L"NVRHI renderer: show the game's frame straight from its render target instead of copying it into a "
                 L"texture first: one full-screen pass less per frame, most noticeable on integrated GPUs. Frames with the "
                 L"overlay (controller prompts) still use the copy.");
        ui.combo(L"Write GPU buffers directly:", {L"Render", L"DirectUpload"}, {0, 1, 2}, Config::render.directUpload,
              [](int n) { return n == 0 ? std::wstring(L"Never") : n == 1 ? std::wstring(L"Integrated GPUs only") : std::wstring(L"Always"); })
            .tip(L"NVRHI renderer: the ground and character meshes are written straight into memory the GPU reads, without "
                 L"a copy through a staging buffer. Integrated GPUs only = where the GPU shares the PC's memory (the "
                 L"log says whether yours does). Always is for testing: a discrete GPU then reads them over PCIe.");
        ui.combo(L"Vulkan upload memory:", {L"Render", L"VulkanUploadLocal"}, {0, 1, 2}, Config::render.vulkanUploadLocal,
              [](int n) { return n == 0 ? std::wstring(L"Driver's choice") : n == 1 ? std::wstring(L"GPU memory on integrated GPUs") : std::wstring(L"GPU memory always"); })
            .tip(L"Vulkan only: keep the buffer the draws' vertices are written into in the GPU's own memory where it "
                 L"has some, instead of the first CPU-visible memory the driver offers (system memory). An experiment "
                 L"for integrated GPUs; on a discrete GPU with resizable BAR the GPU time per frame fell by a fifth.");
        {
            const auto vulkan = [](const Form& f) { return own(f) && f.value(L"Render", L"Api") == L"vulkan"; };
            ui.check(L"Vulkan: wait for the display of the previous frame", {L"Render", L"VkPresentPacing"}, Config::render.vkPresentPacing)
                .enabledIf(vulkan)
                .tip(L"Vulkan only, needs VK_KHR_present_wait (or present_wait2), and only with VSync on: before a frame starts, wait "
                     L"until an earlier one has been shown, so fewer finished frames queue up (about one refresh less delay "
                     L"between the game and the screen, same frame rate). Does nothing with VSync off, where nothing queues. "
                     L"Only helps on slow displays: at 360 Hz with Independent Flip it gained nothing. Ignored where the driver has no present_wait.");
            ui.check(L"Vulkan: driver latency reduction", {L"Render", L"VkLowLatency"}, Config::render.vkLowLatency)
                .enabledIf(vulkan)
                .tip(L"Vulkan only: AMD Anti-Lag (VK_AMD_anti_lag) or NVIDIA Low Latency 2 (VK_NV_low_latency2), whichever the "
                     L"driver has: it holds the frame back until the GPU is nearly ready for it. Ignored where there is neither. "
                     L"The NVIDIA path is not tested.");
            ui.combo(L"Vulkan: present mode:", {L"Render", L"VkPresentMode"}, {0, 1, 2, 3}, Config::render.vkPresentMode,
                  [](int n) { return n == 0 ? std::wstring(L"Automatic") : n == 1 ? std::wstring(L"Mailbox") : n == 2 ? std::wstring(L"FIFO relaxed") : std::wstring(L"FIFO latest ready"); })
                .enabledIf(vulkan)
                .tip(L"Vulkan only. Automatic: FIFO with VSync, else immediate (tearing) or mailbox. Mailbox: no tearing, the newest "
                     L"frame wins, whatever VSync says. FIFO relaxed: VSync, but a late frame is shown at once. FIFO latest ready: "
                     L"VSync, but only the newest finished frame is shown. A mode the GPU lacks falls back to automatic.");
            ui.check(L"Vulkan: exclusive full screen", {L"Render", L"VkFullScreenExclusive"}, Config::render.vkFullScreenExclusive)
                .enabledIf(vulkan)
                .tip(L"Vulkan only, needs VK_EXT_full_screen_exclusive (Windows drivers; mostly useful on Windows 10): when the "
                     L"game's window covers its whole monitor (Display > Fullscreen) the swap chain takes the display exclusively, "
                     L"the way Direct3D's exclusive full screen does. Windows 11 usually reaches the same direct path without it. "
                     L"Alt-Tab hands the display back and the game takes it again when it returns.");
            ui.check(L"Vulkan: swap chain fences", {L"Render", L"VkSwapchainMaintenance"}, Config::render.vkSwapchainMaintenance)
                .enabledIf(vulkan)
                .tip(L"Vulkan only, needs VK_KHR_swapchain_maintenance1 (or the EXT version): each frame's presentation gets a "
                     L"fence, so the swap chain's semaphores are reused only when the presentation engine is done with them.");
        }

        ui.page(L"Performance");
        ui.group(L"Rendering");
        ui.combo(L"Texture memory:", {L"Render", L"TextureBudgetMB"}, {0, 256, 512, 1024, 2048}, Config::render.textureBudgetMB,
              [](int mb) { return mb ? Fmt::format(L"{} MB", mb) : std::wstring(L"Automatic"); })
            .tip(L"Texture memory the game may keep loaded. A zoomed-out view at a high resolution shows far more "
                 L"different ground textures than the original 1024 x 768. Automatic = the game's own value, at least 256 MB.");
        ui.combo(L"Off-screen poses:", {L"Render", L"OffscreenPoses"}, {1, 2, 4, 8}, Config::render.offscreenPoses,
              [](int n) { return n <= 1 ? std::wstring(L"Every frame") : n == 2 ? std::wstring(L"Every 2nd frame") : Fmt::format(L"Every {}th frame", n); })
            .enabledIf([](const Form& f) { return own(f) && f.on(L"Render", L"GpuSkinning"); })
            .tip(L"Characters not drawn in the last frames get their skeleton posed this often instead of every frame "
                 L"(most animated characters are off screen). Every frame = as the game does. Needs GPU animation.");
        ui.check(L"Merge draw calls", {L"Render", L"Batch"}, Config::render.batch)
            .tip(L"Merge the world view's thousands of small draw calls into few large ones. Off = draw as the game does.");
        ui.indent();
        ui.beginEnabledIf(batching);
        ui.check(L"Let the GPU clip merged draws", {L"Render", L"BatchNoClip"}, Config::render.batchNoClip)
            .tip(L"Let the GPU clip merged draws instead of Direct3D 7 on the CPU.");
        ui.check(L"Vertex buffers for merged draws", {L"Render", L"BatchVertexBuffer"}, Config::render.batchVertexBuffer)
            .tip(L"Hand merged draws to Direct3D in vertex buffers instead of plain memory.");
        ui.check(L"Merge 3D models too", {L"Render", L"BatchModels"}, Config::render.batchModels)
            .tip(L"Send 3D models (characters and their shadows) through the same vertex buffers, merged where they can be.");
        ui.check(L"Merge the ground's quads directly", {L"Render", L"BatchGround"}, Config::render.batchGround)
            .tip(L"Hand the ground's quads to the merging directly instead of through three device calls per quad.");
        ui.check(L"Merge the sprites' quads directly", {L"Render", L"BatchSprites"}, Config::render.batchSprites)
            .tip(L"Hand the objects' and water's quads to the merging directly instead of through two device calls each time "
                 L"the texture changes.");
        ui.check(L"Texture atlas:", {L"Render", L"Atlas"}, Config::render.atlas)
            .tip(L"Copy small textures into large shared pages so draws with different textures can be merged too.");
        ui.indent();
        ui.beginEnabledIf([](const Form& f) { return f.on(L"Render", L"Atlas"); });
        ui.combo(nullptr, {L"Render", L"AtlasPageSize"}, {2048, 4096, 8192, 16384}, Config::render.atlasPageSize,
              [](int px) { return Fmt::format(L"{} px", px); })
            .tip(L"Atlas page size in texels (clamped to what the GPU supports).");
        ui.sameLine();
        ui.combo(nullptr, {L"Render", L"AtlasPages"}, {1, 2, 3, 4}, Config::render.atlasPages,
              [](int n) { return Fmt::format(L"{} page{}", n, n == 1 ? L"" : L"s"); })
            .tip(L"Atlas pages per texture format; the least recently used one is reused when full.");
        ui.sameLine();
        ui.combo(nullptr, {L"Render", L"AtlasMaxTextureSize"}, {128, 256, 512, 1024}, Config::render.atlasMaxTextureSize,
              [](int px) { return Fmt::format(L"up to {} px", px); })
            .tip(L"The largest texture copied into the atlas; larger ones are used directly.");
        ui.endEnabledIf();
        ui.endEnabledIf();
        ui.unindent();
        ui.unindent();
        ui.column();
        ui.group(L"Animation");
        ui.check(L"Animate on a second thread", {L"Render", L"AsyncAnimation"}, Config::render.asyncAnimation)
            .tip(L"Advance the 3D animations on a second thread while the frame starts drawing (needs a second CPU core).");
        ui.combo(L"Animation threads:", {L"Render", L"AnimationThreads"}, {0, 1, 2, 3, 4}, Config::render.animationThreads,
              [](int n) { return n == 1 ? std::wstring(L"1 (Granny's own)") : n == 0 ? std::wstring(L"Automatic") : std::to_wstring(n); })
            .tip(L"Threads that sample the characters' animations each frame, split by character. "
                 L"Automatic = CPU cores - 2, at most 4. 1 = as Granny does it, on one thread.");
        ui.indent();
        ui.check(L"Pose the skeletons on those threads too", {L"Render", L"ParallelPosing"}, Config::render.parallelPosing)
            .enabledIf([](const Form& f) { return f.value(L"Render", L"AnimationThreads") != L"1"; })
            .tip(L"Pose the characters' skeletons on the animation threads too, grouped by their root skeleton, instead "
                 L"of one after the other.");
        ui.unindent();
        ui.check(L"Animate one frame ahead", {L"Render", L"AnimationAhead"}, Config::render.animationAhead)
            .enabledIf([](const Form& f) { return f.on(L"Render", L"AsyncAnimation"); })
            .tip(L"With a frame limit or VSync: start the next frame's animation right after the interface, so it runs "
                 L"while the frame waits; the poses are one frame behind the game's clock. Uncapped it changes nothing.");
        ui.group(L"Loading and speed-ups");
        ui.check(L"Hash index for the map records", {L"Render", L"RecordIndex"}, Config::render.recordIndex)
            .tip(L"Hash index in front of the game's record caches (looked up for every ground tile and object).");
        ui.check(L"Light-weight sound lock", {L"Render", L"SoundLock"}, Config::render.soundLock)
            .tip(L"Guard the sound system with a user-mode lock instead of a kernel mutex: the frame takes it several "
                 L"times per object.");
        ui.check(L"Keep the game's files in memory", {L"Render", L"WarmFileCache"}, Config::render.warmFileCache)
            .tip(L"Read the game's pak files and music once in the background, so that the game's reads while playing "
                 L"come from Windows' file cache instead of the drive (each read from an idle drive was a hitch).");
        ui.check(L"Faster math helpers", {L"Render", L"FastMath"}, Config::render.fastMath)
            .tip(L"Replace the game's slow x87 math (float to integer conversion, the teleporter ripple's sine and "
                 L"cosine) with faster code that gives the same results.");
        ui.check(L"Faster animation math", {L"Render", L"GrannySimd"}, Config::render.grannySimd)
            .tip(L"Replace the hottest x87 code of the animation library (bone name search, bone transforms and "
                 L"skinning matrices) with SSE2 that gives the same results.");
        ui.check(L"Faster unpacking (libdeflate)", {L"Render", L"FastInflate"}, Config::render.fastInflate)
            .tip(L"Unpack the textures and maps the game loads while new areas stream in with libdeflate instead of the "
                 L"game's zlib: the same data in about a third of the time.");
        ui.check(L"Small file reads from memory", {L"Render", L"ReadCache"}, Config::render.readCache)
            .tip(L"Answer the game's thousands of small map reads per area change from 64 KB blocks in memory instead "
                 L"of a seek and a read system call each (32 MB at most).");

        ui.page(L"Controller");
        ui.group(L"Controller");
        ui.check(L"Play with a controller", {L"Controller", L"Enabled"}, Config::controller.enabled)
            .tip(L"Play with a controller (Xbox, PlayStation, Switch), as in Diablo 2 Resurrected: the left stick walks, the "
                 L"buttons attack the nearest enemy, cast combat arts, drink potions and open windows. Whatever you used "
                 L"last, controller or keyboard and mouse, is in charge. Its buttons and settings are in the game's "
                 L"Options when you open them with the controller (SacredBild (Direct3D 9) renderer).");
        ui.indent();
        ui.beginEnabledIf(controllerOn);
        ui.combo(L"Dead zone:", {L"Controller", L"Deadzone"}, withValue({10, 15, 20, 24, 30, 40}, Config::controller.deadzone),
              Config::controller.deadzone, [](int n) { return Fmt::format(L"{} %", n); })
            .tip(L"How much of a stick's travel around its center is ignored.");
        ui.combo(L"Cursor speed:", {L"Controller", L"CursorSpeed"}, withValue({450, 600, 900, 1200, 1800}, Config::controller.cursorSpeed),
              Config::controller.cursorSpeed, [](int n) { return Fmt::format(L"{} px/s", n); })
            .tip(L"How fast the cursor moves at full deflection, in 1024 x 768 pixels per second.");
        ui.combo(L"Walk ahead:", {L"Controller", L"MoveRadius"}, withValue({100, 160, 240, 320}, Config::controller.moveRadius),
              Config::controller.moveRadius, [](int n) { return Fmt::format(L"{} px", n); })
            .tip(L"How far ahead of the hero the left stick walks to, in screen pixels.");
        ui.combo(L"Aim range:", {L"Controller", L"AimRange"}, withValue({300, 450, 600, 900}, Config::controller.aimRange),
              Config::controller.aimRange, [](int n) { return Fmt::format(L"{} px", n); })
            .tip(L"Aim assist: enemies within this many pixels of the hero are targeted.");
        ui.combo(L"Aim cone:", {L"Controller", L"AimCone"}, withValue({45, 60, 90, 120, 180, 360}, Config::controller.aimCone),
              Config::controller.aimCone, [](int n) { return Fmt::format(L"{} degrees", n); })
            .tip(L"Aim assist prefers enemies within this many degrees around the direction you aim.");
        ui.check(L"Walk with a half-pushed stick", {L"Controller", L"Walk"}, Config::controller.walk)
            .tip(L"The left stick pushed less than halfway walks (as Shift) instead of running.");
        ui.check(L"Combat art buttons click the target", {L"Controller", L"ArtClick"}, Config::controller.artClick)
            .tip(L"A combat art slot button selects the slot and right-clicks the target, as the keys 6-0 and a click.");
        ui.check(L"Aim at enemies by themselves", {L"Controller", L"AutoAim"}, Config::controller.autoAim)
            .tip(L"Enemies near where you aim are targeted by themselves. Off: only the ones chosen with the right stick.");
        ui.check(L"Keep the target lock after a kill", {L"Controller", L"KeepLock"}, Config::controller.keepLock)
            .tip(L"A target lock moves on to the next enemy after a kill instead of ending.");
        ui.combo(L"Target switching:", {L"Controller", L"TargetSwitchSensitivity"},
              withValue({10, 25, 50, 75, 100}, Config::controller.targetSwitchSensitivity), Config::controller.targetSwitchSensitivity,
              [](int n) { return n == 50 ? std::wstring(L"50 (normal)") : std::to_wstring(n); })
            .tip(L"How little the right stick has to be pushed to switch to another target (higher = less).");
        ui.check(L"Highlight the target", {L"Controller", L"TargetGlow"}, Config::controller.targetGlow)
            .tip(L"The targeted enemy pulses brighter.");
        ui.check(L"Radial menu on LT", {L"Controller", L"Radial"}, Config::controller.radial)
            .tip(L"Holding LT opens a radial menu; the D-pad's left and right then cycle usable things.");
        ui.check(L"Button prompts", {L"Controller", L"Prompts"}, Config::controller.prompts)
            .tip(L"Button icons beside what a button does (SacredBild (Direct3D 9) renderer).");
        ui.endEnabledIf();
        ui.unindent();

        ui.page(L"Advanced");
        ui.group(L"Frame timing");
        ui.combo(L"In menu:", {L"Display", L"FpsLimitMenu"}, {0, 15, 20, 30, 60},
              std::max(Config::display.fpsLimitMenu, 0), fps)
            .tip(L"Frame limit in the main menu (no game running). The menu needs no more than 30 frames per second.");
        ui.combo(L"In the background:", {L"Display", L"FpsLimitInactive"}, {0, 10, 15, 20, 30, 60},
              std::max(Config::display.fpsLimitInactive, 0), fps)
            .tip(L"Frame limit while the game is in the background (another window has the focus), in game and in the menus.");
        ui.combo(L"Frames queued:", {L"Display", L"MaxFrameLatency"}, {1, 2, 3}, Config::display.maxFrameLatency,
              [](int n) { return n <= 0 ? std::wstring(L"Driver default") : n == 1 ? std::wstring(L"1 (lowest latency)") : std::to_wstring(n); })
            .enabledIf(own)
            .tip(L"Frames the CPU may prepare ahead of the GPU. 1 = lowest input latency. "
                 L"Needs one of SacredBild's renderers.");
        ui.group(L"Game fixes");
        ui.check(L"Area attacks reach into neighbouring sectors", {L"Game", L"AreaSectors"}, Config::game.areaSectors)
            .tip(L"Area combat arts (Multi-Hit, area attacks) always search the eight sectors around the spot. The game "
                 L"only does when the spot is within 80 units of them, so areas next to a sector border missed "
                 L"creatures next door.");
        ui.column();
        ui.group(L"DirectDraw");
        ui.edit(L"Chain ddraw:", {L"DDraw", L"Chain"}, Config::ddraw.chain)
            .enabledIf([](const Form& f) { return !own(f); })
            .tip(L"Chain-loaded ddraw renderer: the ddraw.dll to load behind SacredBild, relative to the game folder "
                 L"(DDrawCompat or another wrapper). Empty = Windows' own ddraw.dll.");
        ui.edit(L"d3d9.dll:", {L"DDraw", L"D3D9"}, Config::ddraw.d3d9Path)
            .enabledIf(d3d9)
            .tip(L"SacredBild (Direct3D 9) renderer: the d3d9.dll to use, e.g. DXVK's (relative to the game folder or "
                 L"absolute). Empty: a d3d9.dll next to the game exe if there is one, else Windows' own.");
        ui.check(L"Movies through Media Foundation", {L"DDraw", L"MediaFoundation"}, iniMediaFoundation(ini))
            .enabledIf([](const Form& f) { return !own(f); })
            .tip(L"Play the intro and cutscene movies through Media Foundation instead of the game's DirectShow path "
                 L"(the window stays responsive). Always on with the SacredBild (Direct3D 9) renderer.");
        ui.group(L"Screenshots and diagnostics");
        ui.combo(L"Screenshots:", {L"Screenshot", L"Format"}, {{L"PNG", L"png"}, {L"JPEG (smaller)", L"jpg"}},
              Config::screenshot.jpeg ? L"jpg" : L"png")
            .tip(L"Print Screen saves the whole screen as Capture\\shotNNNN.png (or .jpg) in the game folder.");
        ui.combo(L"Crash dumps:", {L"Debug", L"CrashDump"}, {{L"Off", L"0"}, {L"Small", L"1"}, {L"All memory (large)", L"2"}},
              std::to_wstring(Config::debug.crashDump))
            .tip(L"When the game crashes, write SacredBild-crash-<date>-<time>.dmp next to the game exe (please attach "
                 L"it to bug reports). Small = threads and the memory they point to; all memory = hundreds of MB.");
        ui.check(L"Frame statistics", {L"Debug", L"D3DStats"}, Config::debug.d3dStats)
            .width(86)
            .tip(L"Log draw-call statistics and frame timings once per second to SacredBild.log.");
        ui.sameLine();
        ui.check(L"UI trace", {L"Debug", L"UiTrace"}, Config::debug.uiTrace)
            .tip(L"Press Scroll Lock in game to log one frame of UI drawing (what is drawn where, and by which game "
                 L"code) and the tooltips shown during the next 5 seconds to SacredBild.log.");
        ui.check(L"Movie fallback", {L"Debug", L"MovieFallback"}, Config::debug.movieFallback)
            .width(86)
            .tip(L"Play the movies through the fallback (DirectShow into a system memory surface) even where Media "
                 L"Foundation works, as on systems without it (Windows 7, Windows N editions, Wine).");
        ui.sameLine();
        ui.check(L"Skinning check", {L"Debug", L"SkinCheck"}, Config::debug.skinCheck)
            .tip(L"Compare Granny's character skinning with SacredBild's own, logged every 10 seconds.");
        ui.check(L"Animation threads check", {L"Debug", L"AnimationCheck"}, Config::debug.animationCheck)
            .enabledIf([](const Form& f) { return f.value(L"Render", L"AnimationThreads") != L"1"; })
            .tip(L"Every 2 seconds, sample the characters' animations on one thread and on the animation threads from "
                 L"the same state and compare the results (logged). A difference keeps them on one thread.");
        constexpr const wchar_t* kProfilerTip =
            L"Sample the presenting thread at this interval and write SacredBild-profile.txt every 15 seconds.";
        ui.check(L"Profiler, every", {L"Debug", L"Profiler"}, Config::debug.profiler).tip(kProfilerTip);
        ui.beginEnabledIf([](const Form& f) { return f.on(L"Debug", L"Profiler"); });
        ui.sameLine();
        ui.edit(nullptr, {L"Debug", L"ProfilerIntervalUs"}, std::to_wstring(Config::debug.profilerIntervalUs))
            .digits()
            .width(30)
            .tip(kProfilerTip);
        ui.sameLine();
        ui.label(L"µs");
        ui.sameLine();
        ui.check(L"in game only", {L"Debug", L"ProfilerWorldOnly"}, Config::debug.profilerWorldOnly)
            .tip(L"Leave start-up and loading out of the profile: what was sampled before the world was drawn is "
                 L"dropped two seconds after its first frame.");
        ui.endEnabledIf();

        ui.page(L"Network");
        ui.group(L"LAN games");
        ui.check(L"Announce hosted games on every adapter", {L"Net", L"Relay"}, Config::net.relay)
            .tip(L"Hosting: the gameserver Sacred starts for your game announces it on every network adapter (VPN "
                 L"adapters included) with that adapter's address, and to players who list your PC under Hosts.");
        ui.check(L"Send game messages right away", {L"Net", L"NoDelay"}, Config::net.noDelay)
            .tip(L"Send each message to the server right away in both data flow modes. With MODEM/ISDN the game holds "
                 L"small messages back until the previous one is acknowledged (Nagle's algorithm), adding latency. "
                 L"Off = as the game does.");
        ui.edit(L"UDP port:", {L"Net", L"Port"}, std::to_wstring(Config::net.port))
            .digits()
            .width(32)
            .tip(L"Hosting: UDP port for players who list the host under Hosts, for the UDP game connection and for "
                 L"the matchmaker (allow it in the firewall on the host).");
        ui.sameLine();
        ui.edit(L"Join timeout (s):", {L"Net", L"JoinTimeout"}, std::to_wstring(Config::net.joinTimeout))
            .digits()
            .width(30)
            .tip(L"Hosting: seconds a joining player has to send its first message to the gameserver. The game allows "
                 L"5, which slow or distant connections can miss (\"connect timed out\"). Minimum 5.");
        ui.edit(L"Hosts:", {L"Net", L"Hosts"}, widen(Config::net.hosts))
            .tip(L"Joining: PCs whose LAN games should show up although their broadcasts don't reach you (VPNs like "
                 L"WireGuard or Tailscale). Comma-separated IP addresses or names, e.g. 10.8.0.2, 10.8.0.3:2105");
        ui.column();
        ui.group(L"Online games");
        ui.check(L"Game connection over UDP", {L"Net", L"Udp"}, Config::net.udp)
            .tip(L"Carry the game connection over UDP instead of TCP when the other side has this on too: lost "
                 L"packets are resent after about one round trip instead of after 300 ms and more, the connection "
                 L"recovers right away after an outage, and survives a change of your address (Wi-Fi to mobile). "
                 L"Joining a host without it connects over TCP as before. Hosting: allow the UDP port in the "
                 L"firewall.");
        ui.combo(L"Prefer:", {L"Net", L"Prefer"}, {{L"IPv6", L"IPv6"}, {L"IPv4", L"IPv4"}},
              Config::net.preferIpv6 ? L"IPv6" : L"IPv4")
            .enabledIf([](const Form& f) { return f.on(L"Net", L"Udp"); })
            .tip(L"Joining a host that has both IPv4 and IPv6 addresses: the UDP connection is tried over this one "
                 L"first, and over the other one as well if there is no answer within a second.");
        ui.edit(L"Matchmaker:", {L"Net", L"Matchmaker"}, widen(Config::net.matchmaker))
            .tip(L"A SacredBild matchmaking server (name or address, optionally :port, default 2107). Its games show "
                 L"up in the LAN list, and joining one gets you introduced to the host, so that hosts don't need "
                 L"port forwarding (needs the UDP game connection on both sides). Empty = none.");
        ui.check(L"Publish hosted games at the matchmaker", {L"Net", L"Publish"}, Config::net.publish)
            .enabledIf([](const Form& f) { return !f.value(L"Net", L"Matchmaker").empty(); })
            .tip(L"Hosting: list your games at the matchmaker. Its web page shows their name and players, not your "
                 L"address; the SacredBild players it lists them for get the address, as they need it to connect.");

        ui.page(L"HUD layout");
        ui.text(L"With \"Place the HUD windows at the screen edges\" (General tab), each in-game window's 1024 x 768 "
                L"layout moves to its position below. Windows at the same position keep their original arrangement.");
        ui.group(L"Positions");
        ui.beginEnabledIf([](const Form& f) { return f.on(L"UI", L"Anchor"); });
        ui.label(L"");
        ui.sameLine();
        ui.label(L"Horizontal").width(100);
        ui.sameLine();
        ui.label(L"Vertical").width(100);
        const auto position = [](const wchar_t* low, const wchar_t* high) {
            return [=](int v) {
                return v == 0 ? std::wstring(low) : v == 2048 ? std::wstring(L"Center") : v == 4096 ? std::wstring(high)
                                                                                                    : Fmt::format(L"Custom ({})", v);
            };
        };
        for (const HudWindow& window : kHudWindows)
        {
            const Config::Ui::Position& pos = Config::ui.*window.position;
            ui.label(window.label).tip(window.tip);
            ui.sameLine();
            ui.combo(nullptr, {L"UI.Layout", window.key, 0}, {0, 2048, 4096}, pos.x, position(L"Left", L"Right"))
                .width(100)
                .tip(L"Against the left edge, centered or against the right edge of the room the screen leaves around "
                     L"the 1024 x 768 layout at the current UI size.");
            ui.sameLine();
            ui.combo(nullptr, {L"UI.Layout", window.key, 1}, {0, 2048, 4096}, pos.y, position(L"Top", L"Bottom"))
                .width(100)
                .tip(L"Against the top edge, centered or against the bottom edge of the room the screen leaves around "
                     L"the 1024 x 768 layout at the current UI size.");
        }
        ui.button(L"Defaults", [](Form& f) {
              const Config::Ui defaults;
              for (const HudWindow& window : kHudWindows)
              {
                  const Config::Ui::Position& pos = defaults.*window.position;
                  f.set(L"UI.Layout", window.key, Fmt::format(L"{},{}", pos.x, pos.y));
              }
          })
            .tip(L"Back to SacredBild's default positions.");
        ui.endEnabledIf();

        ui.footer();
        ui.check(L"Don't show this window again", {L"Launcher", L"HideSettingsWindow"}, !Config::launcher.settingsWindow)
            .tip(L"Start the game right away from now on. To see this window again, hold Shift while the game starts "
                 L"or set HideSettingsWindow=0 in SacredBild.ini.");
        ui.buttons(L"Play", L"Exit");
    }

    BOOL CALLBACK firstResourceName(HMODULE, LPCWSTR, LPWSTR name, LONG_PTR param)
    {
        auto& out = *reinterpret_cast<std::wstring*>(param);
        out = IS_INTRESOURCE(name) ? Fmt::format(L"#{}", reinterpret_cast<uintptr_t>(name)) : name;
        return FALSE;
    }

    // The exe's first icon group (the one Explorer shows) at the large and small icon sizes.
    class ExeIcons
    {
    public:
        ExeIcons()
        {
            const HMODULE exe = GetModuleHandleW(nullptr);
            std::wstring name;
            EnumResourceNamesW(exe, reinterpret_cast<LPCWSTR>(RT_GROUP_ICON), firstResourceName, reinterpret_cast<LONG_PTR>(&name));
            if (!name.empty())
            {
                big = load(exe, name, SM_CXICON, SM_CYICON);
                small = load(exe, name, SM_CXSMICON, SM_CYSMICON);
            }
        }

        ~ExeIcons()
        {
            for (HICON icon : {big, small})
            {
                if (icon)
                {
                    DestroyIcon(icon);
                }
            }
        }

        ExeIcons(const ExeIcons&) = delete;
        ExeIcons& operator=(const ExeIcons&) = delete;

        HICON big = nullptr;
        HICON small = nullptr;

    private:
        static HICON load(HMODULE exe, const std::wstring& name, int cx, int cy)
        {
            return static_cast<HICON>(LoadImageW(exe, name.c_str(), IMAGE_ICON, GetSystemMetrics(cx), GetSystemMetrics(cy), LR_DEFAULTCOLOR));
        }
    };

    // Writes the changed settings to the ini; true if any were written.
    bool save(const std::vector<Ui::Change>& changes, const std::wstring& ini)
    {
        std::wstring written;
        for (const Ui::Change& change : changes)
        {
            if (!WritePrivateProfileStringW(change.section.c_str(), change.name.c_str(), change.value.c_str(), ini.c_str()))
            {
                const DWORD error = GetLastError();
                LOG("Settings window: writing [{}] {} failed: {}", ascii(change.section), ascii(change.name), error);
                MessageBoxW(nullptr,
                    Fmt::format(L"SacredBild couldn't save the settings to {} (error {}).\n\n"
                                L"The game starts with the settings saved there before.", ini, error).c_str(),
                    L"SacredBild", MB_OK | MB_ICONWARNING);
                break;
            }
            written += Fmt::format(L" [{}] {}={}", change.section, change.name, change.value);
        }
        LOG("Settings window: Play;{}", written.empty() ? " nothing changed" : ascii(written));
        return !written.empty();
    }
}

bool SettingsWindow::wanted()
{
    // Sacred Gear's automation runs (-gear-auto, SACREDGEAR_AUTO=1) never wait for a window nobody can click.
    if (wcsstr(GetCommandLineW(), L"-gear-auto") || GetEnvironmentVariableW(L"SACREDGEAR_AUTO", nullptr, 0) > 0)
    {
        return false;
    }
    return Config::launcher.settingsWindow || (GetAsyncKeyState(VK_SHIFT) & 0x8000) != 0;
}

bool SettingsWindow::show(HMODULE module, const std::wstring& gameDir)
{
    const std::wstring ini = gameDir + L"\\SacredBild.ini";
    Form form;
    declare(form, ini);
    const ExeIcons icons;
    form.icons(icons.big, icons.small);
    switch (form.run(module, L"SacredBild settings"))
    {
    case Form::Result::Failed:
        return true;
    case Form::Result::Cancel:
        LOG("Settings window: Exit");
        return false;
    case Form::Result::Ok:
        break;
    }
    if (save(form.changes(), ini))
    {
        ConfigFile::load(gameDir);
    }
    return true;
}
