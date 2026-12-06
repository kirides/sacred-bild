# Languages

One SacredBild install can run every language you have the files for. You pick the language with one line in
`settings.cfg`, and SacredBild loads that language's text and speech.

Why this is needed: the GOG builds ignore the game's language setting for text and speech. The text is built into the
exe and the speech is always `PAK\sound.pak`. SacredBild loads the language's own files when they exist, and falls
back to what the build ships with.

| What | File SacredBild looks for | Fallback |
|---|---|---|
| Text | `scripts\<code>\global.res` | the text built into the exe |
| Speech | `PAK\sound.<code>.pak` | `PAK\sound.pak` |

The codes are `US DE FR SP IT PL HU JP VC RU CZ`. In file names `<code>` is lower case (`de`).

## Quick start (Windows)

You need SacredBild installed, and a second Sacred Gold install in the language you want (its folder, or its
`sacred.exe` plus `PAK\sound.pak`).

1. Open PowerShell in the SacredBild folder (the one with `import-language.ps1`) and import the other install's
   language into your game folder. This adds German to an English install:

   ```powershell
   .\import-language.ps1 -From "C:\Games\Sacred Gold DE" -Language DE -GameDir "C:\Games\Sacred Gold"
   ```

   Always pass `-GameDir`: its default is the author's own path.

2. Set the same code, in upper case, in `settings.cfg` in the game folder:

   ```
   LANGUAGE : DE
   ```

3. Start the game and look in `SacredBild.log` (game folder) for the `Language:` lines. They name the files in use:

   ```
   Language: DE (settings.cfg LANGUAGE : DE)
   Language: text from .\SCRIPTS\DE\global.res (... strings)
   Language: speech from .\PAK\SOUND.DE.PAK
   ```

Instead of editing `settings.cfg` you can start the game with the code in lower case, which wins over the file:
`sacred.exe de`.

Import options:

- `-NoSpeech`: text only, no speech pak (saves 400 to 470 MB).
- `-HardLink`: link `sound.pak` instead of copying it (same drive only).
- It is safe to run again. Identical files are left alone, and a `global.res` it replaces is first copied to
  `global.res.sacredbild-backup`.

## Quick start (Linux: Wine, Proton, Steam)

Under Wine the language files and `settings.cfg` are ordinary files in the game folder, and SacredBild reads them the
same way. Wine matches file names without regard to case. Two things differ: where the files come from, and how you
set the language.

1. **Get the files.** `import-language.ps1` only runs on Windows: it reads the text out of the exe with Windows APIs.
   Run it on a Windows PC against any folder that contains a `sacred.exe`, then copy the results into your Linux game
   folder with the same relative paths:

   ```
   scripts/de/global.res
   PAK/sound.de.pak
   ```

   Without speech, only `global.res` is needed. If the other install keeps its text in `scripts\<code>\global.res`
   instead of in the exe, copy that file and its `PAK\sound.pak` (renamed to `sound.<code>.pak`) by hand.

2. **Set the language.** Edit `settings.cfg` in the game folder (next to `Sacred.exe`):

   ```
   LANGUAGE : DE
   ```

   Alternatively give the code in lower case as a program argument. In Steam, add it after `%command%` in the launch
   options (the DLL override is what SacredBild needs under Wine and Proton anyway):

   ```
   WINEDLLOVERRIDES="ddraw=n,b" %command% de
   ```

   Plain Wine: `WINEDLLOVERRIDES="ddraw=n,b" wine Sacred.exe de`.

3. **Check `SacredBild.log`** in the game folder for the `Language:` lines shown above.

Steam's `Sacred.exe` is the English GOG exe, so that install already has English text and speech built in; you add
another language with its two files.

## Rules worth knowing

- **`LANGUAGE`** must be one of the codes above, in upper case, exactly. Anything else (`de`, `German`) silently means
  `DE`, and `SacredBild.log` says so (`settings.cfg has LANGUAGE : ..., which is not one of the game's codes`). Both
  GOG installs ship with `LANGUAGE : US`, whatever their language.
- **A missing file is not an error.** The game falls back to its built-in text or to `PAK\sound.pak`, and the log says
  which (`no ..., using the exe's own text`).
- **Speech must match the install's.** `sound.<code>.pak` needs the same number of sounds as `PAK\sound.pak`, since the
  game addresses sounds by slot. If not, or if the file is not a sound pak, the log says so and the normal speech is
  used. A text file the game cannot read is skipped the same way.

## Keeping the install's own language

A GOG install's `scripts\us\global.res` is a copy of its built-in text, so `LANGUAGE : US` keeps the install's own
language until you import another language as `US`. To add English to a German install, import it as `US`:
`LANGUAGE : DE` still gives German (there is no `scripts\de` and no `sound.de.pak`, so the built-in text and
`PAK\sound.pak` are used), and `LANGUAGE : US` gives English.

## Notes

- The language also changes a few things in the game: keyboard input for `PL`, IME and line breaking for `JP` and
  `VC`, no status text on the loading screen for `SP`.
- Savegames store the language. Loading one saved under another code works and only logs the difference.
- **Sacred ReBorn** loads its language files from disk itself, so its text needs no import. SacredBild still picks
  `PAK\sound.<code>.pak` for speech.
- The last two runs' logs are kept as `SacredBild.prev.log` and `SacredBild.prev2.log`.
