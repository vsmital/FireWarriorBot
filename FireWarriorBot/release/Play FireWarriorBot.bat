@echo off
setlocal
pushd "%~dp0" || exit /b 1
if not exist "FireWarrior.exe" (
    echo Extract FireWarriorBot.zip into the Steam game folder next to FireWarrior.exe.
    pause
    popd
    exit /b 1
)
if not exist "fw_mp.asi" (
    echo fw_mp.asi is missing. Extract it from FireWarriorBot.zip into this folder.
    pause
    popd
    exit /b 1
)
start "" ".\FireWarrior.exe" -host -room FWBotTest -fwbot -mplog
set "launch_status=%errorlevel%"
popd
exit /b %launch_status%
