FIRE WARRIOR MULTIPLAYER  -  v0.7 beta
======================================
Brings multiplayer back to Warhammer 40,000: Fire Warrior (Steam version).
The game's online play depended on GameSpy, which closed in 2014. This mod
removes that dependency so you can host and join games again.

What you get
  * The game's own Multiplayer menu works again: Host, and Join by IP address.
  * Deathmatch, Team Deathmatch and Capture the Flag, as in the original.
  * Steam friends list "Join Game" and Steam networking, so no port
    forwarding is needed between Steam friends.   (EXPERIMENTAL, see below)
  * In windowed mode a hosted game keeps running when you switch to
    another window. In full screen the game still stalls while it is
    minimised, so hosts should stay in the game or play windowed.
  * The game's executable is not modified. Everything is applied when the
    game starts and is gone again if you remove the mod.

Status of this beta
  * Menu Host / Join by IP: tested, two copies on one PC.
  * Between two PCs: not yet tested.
  * Steam Join Game and Steam networking: written but NOT yet tested.
  Please report what works and what does not.

INSTALL
  1. Open the game folder: in Steam, right-click the game > Manage >
     Browse local files.
  2. Copy everything inside "game files" into that folder.
  3. Start the game from Steam as usual.

  Already using dxwrapper (for example with the Fire Warrior overhaul mod)?
  Then do NOT copy d3d9.dll, dxwrapper.dll or dxwrapper.ini. Copy only
  fw_mp.asi (and the two .bat files if you want them), open your existing
  dxwrapper.ini and set:
      LoadPlugins                = 1
  The two mods are independent and work together.

HOW TO PLAY
  Host:  Main menu > Multiplayer > Host. Set up the game and wait in the
         ready room for players, then Launch.
  Join by IP:  Main menu > Multiplayer > Join > Enter IP Address, type the
         host's address, select the game in the list, Join.
           - Same home network: use the "Local IP address" shown at the top
             of the host's screen.
           - Over the internet: the host forwards UDP port 3658 on their
             router to their PC and gives out their public IP address.
             Or both use a virtual LAN (Tailscale, ZeroTier, Radmin VPN).
           - 127.0.0.1 is refused by the game; it is not a usable address.
  Join through Steam (experimental):  the host hosts as above. Friends
         right-click the host in the Steam friends list > Join Game.
         No IP address or port forwarding needed.
  Launchers (optional):  "Host multiplayer.bat" and "Join multiplayer.bat"
         start the game straight into hosting / joining an IP address.
         Steam must be running.

  Everyone in a match should run the same game files. If one player uses a
  mod that changes weapons and another does not, their games will disagree.

TROUBLESHOOTING
  * Windows Firewall: allow Fire Warrior when Windows asks.
  * To get a log for a bug report, create an empty file called
    fw_mp_log.txt in the game folder. The game then writes
    fw_mp_FireWarrior.log there. Delete fw_mp_log.txt to turn it off.
  * If a join fails after 20 tries the game closes itself (it may show a
    crash message while closing; that is harmless).
  * The mod only activates on the game build it was made for. On any other
    build it does nothing.

UNINSTALL
  Delete fw_mp.asi (and the .bat files). If you did not have dxwrapper
  before, also delete d3d9.dll, dxwrapper.dll and dxwrapper.ini.

WHAT IS IN THIS PACKAGE
  game files\fw_mp.asi        the mod
  game files\d3d9.dll,
  game files\dxwrapper.dll,
  game files\dxwrapper.ini    dxwrapper by Elisha Riedlinger, used only to
                              load the mod (https://github.com/elishacloud/dxwrapper)
  game files\*.bat            optional launchers
  source\                     full source code of the mod
  licences\                   dxwrapper licence

Not affiliated with or endorsed by Games Workshop, THQ Nordic, Kuju or Valve.
