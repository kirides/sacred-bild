#pragma once
// The game's hotkeys are characters, not keys: its window procedure builds the key event from WM_CHAR and compares the
// character in upper case ('1', 'Q', ' '). A key pressed on the player's behalf therefore has to come with the US
// character of its virtual key: what the layout types for it can be another one (French AZERTY types '&' on the '1'
// key and '-' on the '6' key, a Cyrillic layout a Cyrillic letter on the 'Q' key), and the hotkey does not fire.

// The character for the game's key `vk`, or 0 for a key that is not a digit, a letter or the space bar.
inline char gameKeyChar(int vk)
{
    if ((vk >= '0' && vk <= '9') || vk == ' ')
    {
        return static_cast<char>(vk);
    }
    if (vk >= 'A' && vk <= 'Z')
    {
        return static_cast<char>(vk - 'A' + 'a');
    }
    return 0;
}
