FireWarriorBot for the Steam version of Warhammer 40,000: Fire Warrior

Extract this ZIP into the Steam game folder so that fw_mp_bots.asi and
Play FireWarriorBot.bat sit next to FireWarrior.exe. With Steam running,
open Play FireWarriorBot.bat and wait for Launch to appear in the lobby.

If you already use dxwrapper for another mod, keep your d3d9.dll,
dxwrapper.dll, and dxwrapper.ini. Set LoadPlugins=1 and
LoadFromScriptsOnly=0 under [Plugins] in your existing dxwrapper.ini.
Keep your existing fw_bots.ini if you want to retain custom difficulty
settings.

If you have the original multiplayer patch or FireWarriorBot v0.5.0,
rename the previous fw_mp.asi to fw_mp.asi.disabled. You can keep
that backup beside fw_mp_bots.asi. dxwrapper loads both files if both
end in .asi, including files in the scripts and plugins folders.

Controls and difficulty settings
https://github.com/vsmital/FireWarriorBot

FireWarriorBot builds on Fire Warrior Multiplayer Restored v0.7 beta.
https://www.moddb.com/games/warhammer-40000-fire-warrior/downloads/fire-warrior-multiplayer-restored

This package includes unmodified dxwrapper v1.8.8600.25 binaries by
Elisha Riedlinger. See dxwrapper License.txt for license notices.
The corresponding dxwrapper source is available at
https://github.com/elishacloud/dxwrapper/tree/v1.8.8600.25
