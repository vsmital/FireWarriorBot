# FireWarriorBot

FireWarriorBot adds offline bots to Deathmatch, Team Deathmatch, and
Capture the Flag in the Steam version of Warhammer 40,000: Fire Warrior.
It builds on the
[Fire Warrior Multiplayer Restored v0.7 beta patch](https://www.moddb.com/games/warhammer-40000-fire-warrior/downloads/fire-warrior-multiplayer-restored),
which restored multiplayer after GameSpy shut down. FireWarriorBot ships
with dxwrapper by Elisha Riedlinger to load its multiplayer plugin.

## Start an offline bot match

Bot matches run locally in a regular Fire Warrior game instance.
Dedicated servers and remote players are unsupported in bot mode.

A clean Steam installation is enough. New ZIP builds include `fw_mp_bots.asi`,
the dxwrapper loader, `fw_bots.ini`, and `Play FireWarriorBot.bat`.

1. Download the `FireWarriorBot.zip` asset from [GitHub Releases](https://github.com/vsmital/FireWarriorBot/releases).
2. In Steam, open the game's **Manage** menu and select **Browse local files**.
   Extract the ZIP contents directly into that folder so `fw_mp_bots.asi`
   and `Play FireWarriorBot.bat` sit next to `FireWarrior.exe`.
3. With Steam running, double-click `Play FireWarriorBot.bat`.
   The host lobby can take a moment to show **Launch**. Wait for it to
   appear, then select it to start the match.

If you have the original multiplayer patch or FireWarriorBot v0.5.0,
rename the previous `fw_mp.asi` to `fw_mp.asi.disabled`. You can keep
that backup beside `fw_mp_bots.asi`. dxwrapper loads both files if both
end in `.asi`, including files in the game's `scripts` and `plugins`
folders. The launcher checks those locations for the previous plugin.

When extracting over an existing installation, skip `fw_bots.ini`
to retain your difficulty settings.
If you use dxwrapper for another mod, also skip `d3d9.dll`,
`dxwrapper.dll`, and `dxwrapper.ini`. In your existing `dxwrapper.ini`,
set `LoadPlugins=1` and `LoadFromScriptsOnly=0` under `[Plugins]`.

Existing launch shortcuts using `-fwbot-test` still work.

Deathmatch supports Divided, Assault, Intervention, and Redemption.
Bots patrol from their first spawn on all four maps when they have no
visible or recently seen opponent.
Team Deathmatch and Capture the Flag support Prisoners, Oppression,
Deception, and Ballistic. In Capture the Flag, bots pursue the enemy flag,
carry it home, and try to return their own dropped flag. The game applies
its usual flag and team scoring rules.

When both flags are carried, a team with at least two available non-carrier
bots sends one to escort its carrier. The others chase the opposing carrier.

## Build and release

Each push to `main` builds `FireWarriorBot.zip` and `fw_mp_bots.asi`
in the workflow run's **Artifacts** section. Push a version tag such as
`v0.5.1-beta.1` to publish the install ZIP under **Releases**. Version
tags with a suffix such as `-beta.1` are published as prereleases.
See the [build instructions](FireWarriorBot/source/build.txt) to build
and test the standalone plugin locally.

## Bot controls

| Where | Key | Action |
| --- | --- | --- |
| Host lobby | **F5** | Cycle through Easy, Normal, and Hard. The default is Normal. |
| Host lobby | **F6** | Cycle the starting bot count from 0 to 7, then back to 0. The default is 2. |
| During a round | **F8** | Add one bot, up to 7. This also works in a round that started with zero bots. |
| During a round | **F9** | Remove the highest-numbered bot, even if it is waiting to respawn. |
| During a round | **F7** | End the round and return to the lobby through the results screen. |

The next round uses the bot count selected in the lobby. In team modes,
odd-numbered bots join the opposing team and even-numbered bots join yours.
Removing a bot preserves points already earned by either team. A bot added
to a reused slot starts with zero individual points.

## Tune bot difficulty

The ZIP installs [`fw_bots.ini`](FireWarriorBot/source/fw_bots.ini)
next to `FireWarrior.exe`. Edit the `[Easy]`, `[Normal]`, or `[Hard]` section
and select that profile with **F5** in the lobby. The game reads the file at
the start of each match and uses the built-in default for any missing or
invalid value.

| Setting | Range | Effect |
| --- | --- | --- |
| `ReactionMs` | 0–5000 milliseconds | Delay after spotting an opponent before firing. |
| `SpreadAt30` | 0–10 map units | Maximum sideways aim offset at 30 map units. Higher values make aim less accurate at range. |

The supplied file starts with these values.

```ini
[Easy]
ReactionMs=1100
SpreadAt30=3.2

[Normal]
ReactionMs=350
SpreadAt30=0.95

[Hard]
ReactionMs=0
SpreadAt30=0
```

## Try linear mouse look

In `Engine.INI` next to `FireWarrior.exe`, set `UseRawInputMouse=1` and
`LinearMouseLook=1` under `[Settings]`, then restart the game. In offline
bot matches, the same mouse movement produces the same turn angle across
normal swipe speeds. The in-game mouse sensitivity still controls how far
you turn. Set `LinearMouseLook=0` to restore the stock response.
