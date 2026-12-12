## v0.12.4 (2026-12-12)

- Changed: mipmaps for the ground (`[Render] GroundMips`) are now off by default, as sprite mipmaps already were: fully zoomed out in places with many different textures they caused large lag spikes. A setting already saved in `SacredBild.ini` stays; untick `Mipmaps for the ground` and `Mipmaps for sprites` in the settings window.
- Fixed: with sprite mipmaps on, zoomed far out in busy places the game dropped to about 20 fps and flickered. With more sprite pieces on screen than there are slots, they pushed each other out every frame; now there is room for twice as many, and any that still don't fit are drawn without mipmaps.
- Fixed: a renamed copy of the game, such as a `Sacred_LAA.exe` with the large address aware flag, loads Sacred Gear and its mods again. Before, only an exe named `sacred.exe` or `SacredReborn.exe` did; now every exe does except the blocked third-party builds.
- Improved: the game's 16-bit images are now kept 16-bit on the graphics card instead of being widened to 32-bit, which halves the memory they take there. In a busy town this left the game about 65 MB more address space and drew a little faster.

## v0.12.3 (2026-12-12)

- Improved: Sacred Gear's mod screens draw with fewer draw calls and less processor time on Direct3D 9.

## v0.12.2 (2026-12-11)

- Fixed: the settings window shown at game start asks for the foreground once it is on screen, and flashes in the task bar if Windows refuses, so it is not left unnoticed behind the program that started the game.

## v0.12.1 (2026-12-10)

- Fixed: with the Direct3D 12 renderer the game could run out of memory after loading in busy areas. Loading now sends textures to the graphics card in parts instead of all at once, which leaves far more of the game's limited memory free (largest free block 130 to 370 MB in a test).
- Changed: `SpriteArrays` and `GroundCompression` are now on by default. They use less video memory and leave more of the game's memory free (with both, the largest free block grew to about 440 MB in the same test).

## v0.12.0 (2026-12-10)

- Fixed: the game could crash while closing (`Backend=nvrhi`, mostly with Direct3D 12).
- Fixed: thin light lines on roofs, walls and cliffs when zoomed.
- Fixed: after the savegame window, the mouse wheel zoomed in jumps instead of smoothly.
- Fixed: zooming in late in a long session could freeze the picture. The NVRHI backend also uses less of the game's limited memory.
- Improved: higher frame rate with many creatures on screen (about 8 percent with 300 extra ones in a test), through faster versions of the animation library's math (`[Render] GrannySimd`, on by default).
- Improved: characters are drawn with fewer GPU commands (`[Render] BatchSkinned`, on by default).
- Improved: the ground no longer shimmers when zoomed out and is faster to draw, especially on integrated graphics (`[Render] GroundMips`, `GroundOnePass`, `GroundAnisotropy`).
- Improved: loading textures and ground takes less CPU time.
- New, off by default: smoother distant sprites (`SpriteMips`), less video memory for sprites and ground (`SpriteArrays`, `GroundCompression`), instanced characters (`InstanceSkinned`), trimmed sprites (`TrimSprites`).
- New: the settings window has controls for nearly every `SacredBild.ini` setting.

## v0.11.2 (2026-12-10)

- Fixed: inside Shaddar's Tower, zooming out showed the tower cut off in a straight line with white squares above it. The map has placeholder objects where the indoor roof pieces were never made; each one now shows the roof piece it stands in for, so the tower keeps its full roof.

## v0.11.1 (2026-12-09)

- Fixed: area attacks like Multi-Hit could miss enemies standing just across an invisible map border until the hero moved. They now always look at the neighbouring areas too (`[Game] AreaSectors`, on by default).

## v0.11.0 (2026-12-09)

- Improved: faster drawing with the NVRHI backend (`[DDraw] Backend=nvrhi`): textures sit in one table the shader indexes, so a texture change binds nothing (`bindless`), pak textures stream in on SacredBild's own threads (`textureStreaming`), the ground needs no texture atlas, and draws write their vertices, indices and constants in bulk. Both new options are on by default.
- Improved: the NVRHI D3DStats log also shows the render thread's time and the game's wait for it.

## v0.10.2 (2026-12-08)

- Fixed: LAN and Internet games no longer freeze for good while loading when the world already holds tens of thousands of objects and a hero brings many items along. The game asked the server for more free object numbers and then never listened for the answer.

## v0.10.1 (2026-12-06)

- Fixed: The game slowing down after a few minutes of play, worst near villages: once the ground tile cache was full, every newly visible tile made the game search all 32768 entries for the oldest one (a quarter of a millisecond each, several times a frame). The oldest eighth is now cleared in one go, so a miss costs about a microsecond.

## v0.10.0 (2026-12-05)

- New: Controller layout overlay: a drawing of your pad that shows what every button does with your current bindings, in Xbox, PlayStation or Switch labels. Open it from the radial menu (Menus, Controls) or with Y in the controller Options screen; B closes it.

## v0.9.0 (2026-12-03)

- New: controller radial menu. Hold LT for a wheel of potions, weapon slots, combat art slots and menus; LB / RB turn its pages, a stick picks, letting go does it, B closes it. The LT combinations still work (`[Controller] Radial`).
- New: controller target lock. A flick of the right stick switches to another enemy, R3 locks it (R3 still shows the overview map when there is no enemy). Settings for keeping the lock after a kill, switching sensitivity and turning aim assist off.
- New: D-pad left / right go through the items, doors and people around the hero, and A uses the chosen one.
- New: aim combat arts at the ground: push the right stick, press a combat art button, move the reticle and let go to cast.
- Improved: the controller targets an enemy also while you walk or stand, so the highlight shows who you would hit.
- Improved: the enemy the controller targets now pulses brighter, so it is easy to make out (`[Controller] TargetGlow`, also a check box in the Options).

## v0.8.1 (2026-12-01)

- Fixed: on the NVRHI renderer with Direct3D 12 (`Api=d3d12`), a box outline the game draws as a line strip (such as around some labels) was missing, and the log showed `RHI error: PrimitiveType unsupported by this device` and `pipeline ... could not be created`. Line strips now draw.
- Fixed: on the NVRHI renderer with Direct3D 12, a long game could fill the 2048-slot sampler heap (`Failed to grow a descriptor heap!`), after which draws with new texture combinations broke or went missing. The cache of texture bindings now starts over at 512 entries, well before that.
- Under the hood: the log names the primitive type when a pipeline cannot be created and the heap size, use and error when a descriptor heap cannot grow.

## v0.8.0 (2026-12-01)

- New: HD Fonts (`[UI] NativeFonts`) now work on the Direct3D 9 renderer too, not only on NVRHI: the game's text is drawn again at the UI's scale, so it is sharp instead of stretched from 1024 x 768. Same picture as on NVRHI.
- Changed: the HD Font setting moved from the NVRHI page of the settings window to the General page, next to the other interface settings. The ini key stays `[UI] NativeFonts`.

## v0.7.0 (2026-11-30)

- New: Vulkan renderer runs on Vulkan 1.1 and up (dynamic rendering, synchronization2, timeline semaphores and demote-to-helper from their extensions on drivers below the version that made them core).
- New: optional Vulkan extras, each a row in the settings window and off by default: `VkPresentPacing` (wait for the display of the previous frame), `VkLowLatency` (AMD anti-lag / NVIDIA low latency 2), `VkPresentMode`, `VkSwapchainMaintenance` and `VkFullScreenExclusive` (exclusive full screen) in `[Render]`.
- New: `[Render] AsyncRecording` records the GPU calls on the game's threads and replays them on the render thread (NVRHI backends); settings window row.
- New: `[Render] DirectPresent` shows the game's frame straight from its render target without the full-screen copy first; settings window row.
- New: `[Render] DirectUpload` writes the ground and skin buffers directly on unified-memory GPUs (integrated graphics); `[Render] VulkanUploadLocal` puts Vulkan's upload buffers in device-local host-visible memory. Both have settings window rows.
- Changed: fewer lookups and state setup per draw on the NVRHI backends; the batcher submits from user memory; HD Fonts page lookups no longer take a lock per draw.
- Fixed: the crash profiler no longer crashes when it reads unmapped stack words.

## v0.6.1 (2026-11-28)

- Changed: the build lists the new Sacred Gear sources; nothing changes in how the game looks or runs.

## v0.6.0 (2026-11-28)

- New: The Alt labels (names of items, NPCs and objects, dialog texts) scale with the screen: setting `LabelScale` in `[UI]` (0 = by the screen height, 1 at up to 1080p and 2 at 4k; otherwise a factor, 1 = the game's own size). They grow upward from where the game put them.
- New: `Zoom=Original` is no longer far away on big screens: setting `OriginalScale` in `[Camera]` (0 = by the screen height, so the three steps are 0.25 / 0.5 / 1 at 4k; 1 = the game's own).
- Fixed: on Sacred ReBorn the menu crashed in about 4 of 10 starts (the game's image loader); the menu loop keeps its short sleep there again.

## v0.5.0 (2026-11-28)

- New: Sacred Gear can give an item type textures of its own for its inventory icon (`SacredBild_TypeTextureSet`, `SacredBild_IconBegin` / `SacredBild_IconEnd`): the Direct3D renderer applies them to the meshes of the game's icon draw. It works on the Direct3D 9 renderer and on the NVRHI renderer (Direct3D 12 and Vulkan).

## v0.4.1 (2026-11-28)

- Fixed: on the NVRHI renderer, leaving a game with "Beenden" no longer crashes. Merged draws kept pointers to texture binding sets that were freed when a texture was released.
- Fixed: SacredClosedNet.exe gets SacredBild's game hooks (HD, UI scaling) instead of a plain pass-through; a missing optional address in that build no longer switches every hook off (only the language setting stays off).

## v0.4.0 (2026-11-28)

- New (experimental): the NVRHI renderer, SacredBild's own renderer on Direct3D 12 or Vulkan (`[DDraw] Backend=nvrhi`, chosen in the settings window). If neither API starts, it falls back to the Direct3D 9 renderer. It draws on a render thread of its own and draws the world's buildings, trees, props, water, lava and blob shadows itself in few large draws. It also merges particle effects, rain and the interface's quads.
- New on the NVRHI renderer: SMAA, GPU animation, the ground kept on the GPU, SacredBild's own screens and controller prompts, and world supersampling (`[Render] WorldScale`, 1.5x or 2x).
- New on the NVRHI renderer: an optional xBR-style filter that smooths the diagonal edges of the ground and sprites when zoomed in (`[Render] SpriteFilter`).
- New on the NVRHI renderer: HD Font (`[UI] NativeFonts`). The game's text is drawn again with the same font at the UI's size, so it is sharp instead of stretched up from 1024 x 768.
- New on the NVRHI renderer: compiled shaders are kept between runs, so later starts are faster (`[Render] PipelineCache`). Textures and vertex buffers come from shared memory blocks, which cuts hitches when new areas stream in (`[Render] PlacedResources`).
- New on the NVRHI renderer: Sacred Gear's mod windows are drawn directly by SacredBild instead of through Direct3D 7 calls (`[Render] GearGfx`).
- Faster: fewer hitches when new areas stream in. The game's packed textures and maps are unpacked about three times faster (`[Render] FastInflate`), and its many small map reads come from memory (`[Render] ReadCache`). Both work with every renderer.
- Faster: the characters' skeletons are posed on the animation threads (`[Render] ParallelPosing`). With a frame limit or VSync, the next frame's animation can start while the frame waits (`[Render] AnimationAhead`).
- Settings window: every ini option now has a control. A new NVRHI tab appears only while that renderer is chosen, and the new Performance and Controller tabs take options from Advanced.
- Fixed (NVRHI): the overview map (Tab) showed artifacts and flickering pixels.

## v0.3.7 (2026-11-26)

- Under the hood: Sacred Bild's Direct3D 9 backend is also built into the new Sacred Gear UI sandbox, which draws mod windows through it outside the game; nothing changes in game.

## v0.3.6 (2026-11-25)

- Under the hood: Sacred Gear's mod windows can now be drawn from vertex buffers that hold screen positions already; Sacred Bild passes those draws straight through instead of applying its 3D overlay mapping to them.

## v0.3.5 (2026-11-25)

- Fixed: Steam. The previous update stopped Sacred Bild from finding the game's code in Steam's `Sacred.exe` (its code is encrypted on disk and only decoded in memory), so features that need those addresses stayed off. Sacred Bild now notices that the file differs from the running code and searches the running code instead; GOG and ReBorn still use the file. We are sorry for the inconvenience this caused Steam players.
- Fixed: the menus are paced by `[Display] FpsLimitMenu` again instead of being held near 30 fps by the game's 20 ms sleep. The fix for that had silently stopped working because its address was no longer found.

## v0.3.4 (2026-11-25)

- New: model tints for Sacred Gear mods (`SacredBild_TintSet`, `SacredBild_TintClear`): a creature's model is drawn with a colour multiplied over it, whole or per mesh, through one more texture stage; its shadow stays untinted.
- New: model textures for Sacred Gear mods (`SacredBild_TextureSet`, `SacredBild_TextureResolver`): a mesh of a creature's model is drawn with another texture of Sacred Gear's (a Texture.pak image or an image file of a mod).

## v0.3.3 (2026-11-25)

- Fixed: with a Beastmaster animal along, the shadows of NPCs, companions and your hero were drawn displaced and wrongly sized. Only the animals' own shadows are scaled now.

## v0.3.2 (2026-11-25)

- Fixed: after a Beastmaster animal was dismissed or fell, other creatures (NPCs, wolves) could get a shadow drawn too large and far from them. The pets module now forgets a dismissed animal's model handle before another object reuses it.

## v0.3.1 (2026-11-25)

- Under the hood: no change to the game. The version only moves because the mod index was refreshed after 0.3.0.

## v0.3.0 (2026-11-25)

- New: `Fullscreen` in the Display settings (`[Display] Fullscreen`): the window covers the whole screen at any resolution, e.g. 1024x768 or 1280x720 on a 1920x1080 screen, and the picture is scaled up to it. `Fit` keeps the picture's proportions with black bars, `Stretch` fills the screen. The mouse follows the scaled picture.
- Fixed: rain (and the other weather overlays) covered only part of the screen, e.g. two thirds of the width at 1920x1080 with the right third dry. The weather effects keep the screen size they saw when they were created; SacredBild now sets the real size every frame.

## v0.2.15 (2026-11-25)

- Under the hood: no ddraw.dll code changed; only the build files changed, to compile the new Sacred Gear sources (DDS images, packs) and link zlib.

## v0.2.14 (2026-11-25)

- New: pets for Sacred Gear: creatures drawn larger with their shadow, and optionally left out of world clicks and hover.
- Under the hood: new exports `SacredBild_PetSet` and `SacredBild_PetClear`, used by Sacred Gear.

## v0.2.13 (2026-11-24)

- Under the hood: no ddraw.dll code changed; the build only tracks the SacredGear icon font as a rebuild input.

## v0.2.12 (2026-11-24)

- Under the hood: no ddraw.dll code changed; the version bump hook can be skipped with SACRED_NO_BUMP=1.

## v0.2.11 (2026-11-22)

- Fixed: world view fields are checked against the game's code; on a moved layout the features stay off.
- Improved: on such exes the ground mesh, zoom, aim assist and water list switch off, with a log line saying why.

## v0.2.10 (2026-11-22)

- Fixed: ddraw.dll's file properties showed version 0.1.0; they now show the real version and git commit.
- Under the hood: version resources are generated at build time from the version files and the git commit.

## v0.2.9 (2026-11-22)

- Under the hood: version bump only; ddraw.dll code is unchanged since 0.2.8, the release's work was in SacredGear.

## v0.2.8 (2026-11-22)

- Fixed: zooming out over water crashed ReBorn exes (water tile list at the wrong offset).

## v0.2.7 (2026-11-22)

- Under the hood: no ddraw.dll code changed; the build only adds the SacredGear particle-effect module.

## v0.2.6 (2026-11-22)

- Fixed: menus were capped near 30 fps by a 20 ms sleep; they now follow [Display] FpsLimitMenu.
- Improved: the README recommends Gear Mod Manager for installation, manual steps kept below.
- Under the hood: the release no longer builds or attaches the matchmaker server; CI checks sacred-dsoal.json.

## v0.2.5 (2026-11-21)

- Improved: Menu screens laid out beyond 1024x768 are drawn and clicked at their native size, on any exe.
- Fixed: ReBorn's character selection screen uses the native full-screen layout at HD sizes.

## v0.2.4 (2026-11-21)

- Improved: Controller button prompts show only on the button the pad is on, not on every control.
- Improved: The pad leaves a scroll list at its top or bottom and moves on to the control beyond it.

## v0.2.3 (2026-11-21)

- Under the hood: vcpkg dependencies pinned to a fixed builtin-baseline for reproducible builds.

## v0.2.2 (2026-11-21)

- New: The Sacred Gear Mods screen is an RmlUi document, paged with LB / RB.
- New: LB / RB page any open Sacred Gear screen or window; Select presses the escape menu's Mods button.
- Improved: Controls that draw their own button prompt no longer get a second prompt beside them.
- Improved: The D-pad scrolls RmlUi scroll areas, and pad focus skips controls out of sight.
- Improved: Sacred Gear button icons use nearest-texel filtering, so they stay sharp.
- Under the hood: New SacredBild_UiPostScroll, UiTakePage, UiPostPage, UiTakeSelect, UiSetNativePrompts exports.

## v0.2.1 (2026-11-21)

- Fixed: Controller input lost after a game started, as Sacred Gear took over the window's message chain.
- Under the hood: New SacredBild_SubclassWindow export, called by Sacred Gear before its own window procedure.
- Under the hood: Controller context changes are logged with their reasons; the walk trace logs are removed.

## v0.2.0 (2026-11-21)

- New: FpsLimitMenu setting in SacredBild.ini (default 30) and an "In menu:" option in settings.
- Improved: Menu and background frame limits now hold in the main menu, even for frames that skip the game's limiter.
- Improved: In the menus, the background limit (FpsLimitInactive) applies as the lower of it and the menu limit.

## v0.1.2 (2026-11-20)

- New: Sacred Gear RmlUi documents, HTML and CSS mod screens (prototype, gear.ui.rml).
- New: Controller button prompts in RmlUi documents through gear:pad/<button> images and the body.pad class.
- New: Xbox, PlayStation and Switch style controller icons for Sacred Gear (SacredBild_PadGlyph).
- Fixed: RmlUi documents load without URL errors, and body class and tag defaults work.
- Improved: A pad press from Sacred Gear switches the prompts to controller style, as a real press does.
- Under the hood: RmlUi and stb_image added as build dependencies in vcpkg.json and CMake.

## v0.1.1 (2026-11-19)

- Fixed: Crash with many creatures coming and going, as the GPU skinning stats read freed skeletons.

## v0.1.0 (2026-11-19)

- New: Direct3D 9 renderer behind the game's DirectDraw calls, shipped as the SacredBild ddraw.dll.
- New: SMAA anti-aliasing and sharpening filters for the game image.
- New: GPU skinning for characters and creatures.
- New: Frame rate limit for the game, set with FpsLimit in SacredBild.ini.
- New: Controller support with gamepad bindings, click-to-walk and aim assist.
- New: Resolution, window fit and zoom handling for the game window.
- New: Faster loading through a file cache, a map cache and parallel model loading.
- New: Screenshots and crash dump files written when the game crashes.
- New: Controller navigation of Sacred Gear mod screens and windows.
