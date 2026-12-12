@echo off
setlocal
pushd "%~dp0" || exit /b 1
if not exist "FireWarrior.exe" (
    echo Extract FireWarriorBot.zip into the Steam game folder next to FireWarrior.exe.
    pause
    popd
    exit /b 1
)
if not exist "fw_mp_bots.asi" (
    echo fw_mp_bots.asi is missing. Extract it from FireWarriorBot.zip into this folder.
    pause
    popd
    exit /b 1
)
for %%P in ("fw_mp.asi" "scripts\fw_mp.asi" "plugins\fw_mp.asi") do if exist "%%~P" (
    echo Found the previous multiplayer plugin at "%%~P".
    echo Rename that file to fw_mp.asi.disabled before starting FireWarriorBot.
    pause
    popd
    exit /b 1
)
start "" ".\FireWarrior.exe" -host -room FWBotTest -fwbot -mplog
set "launch_status=%errorlevel%"
popd
exit /b %launch_status%
