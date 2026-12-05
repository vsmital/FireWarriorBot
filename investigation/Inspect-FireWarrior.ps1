# Read actor state from the isolated Fire Warrior test copy while a match is active.
param(
    [ValidateSet('Host', 'Client')]
    [string]$Instance = 'Host'
)

$testFolder = if ($Instance -eq 'Client') { 'runtime-client' } else { 'runtime' }
$gamePath = (Resolve-Path -LiteralPath (Join-Path $PSScriptRoot "$testFolder/FireWarrior.exe")).Path
$expectedHash = 'C937773509A96EB372C4BA1A6BA6B69C031858F32641B011256ABA05B99D2B8A'
if ((Get-FileHash -LiteralPath $gamePath).Hash -ne $expectedHash) {
    throw 'The test executable does not match the analyzed Steam build.'
}

$processes = @(Get-Process -Name FireWarrior -ErrorAction SilentlyContinue | Where-Object Path -eq $gamePath)
if ($processes.Count -ne 1) {
    throw "Expected one running instance from investigation/$testFolder."
}

if (-not ('FireWarriorInspection' -as [type])) {
    Add-Type -TypeDefinition @'
using System;
using System.ComponentModel;
using System.Runtime.InteropServices;

public static class FireWarriorInspection {
    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern IntPtr OpenProcess(int access, bool inherit, int id);
    [DllImport("kernel32.dll", SetLastError = true)]
    private static extern bool ReadProcessMemory(IntPtr process, IntPtr address, byte[] output,
        UIntPtr size, out UIntPtr read);
    [DllImport("kernel32.dll")]
    public static extern bool CloseHandle(IntPtr handle);

    public static IntPtr OpenReadOnly(int id) {
        const int ProcessVmRead = 0x10;
        IntPtr process = OpenProcess(ProcessVmRead, false, id);
        if (process == IntPtr.Zero) throw new Win32Exception();
        return process;
    }

    public static uint ReadUInt32(IntPtr process, uint address) {
        byte[] output = new byte[4];
        UIntPtr read;
        if (!ReadProcessMemory(process, new IntPtr(address), output, (UIntPtr)4, out read)) {
            throw new Win32Exception();
        }
        if (read.ToUInt64() != 4) throw new InvalidOperationException("Incomplete memory read.");
        return BitConverter.ToUInt32(output, 0);
    }
}
'@
}

$gameHandle = [FireWarriorInspection]::OpenReadOnly($processes[0].Id)
function Read-GameWord([uint32]$address) {
    [FireWarriorInspection]::ReadUInt32($gameHandle, $address)
}

function Read-GameFloat([uint32]$address) {
    [BitConverter]::ToSingle([BitConverter]::GetBytes((Read-GameWord $address)), 0)
}

try {
    if ((Read-GameWord 0x7be7f8) -ne 4) {
        throw 'Start a multiplayer match before inspecting actors.'
    }
    $mission = Read-GameWord 0x7be7e0
    if ($mission -eq 0) { throw 'The multiplayer mission is not loaded.' }
    $actorTable = Read-GameWord ($mission + 0x9c)
    if ($actorTable -eq 0) { throw 'The multiplayer actor table is not loaded.' }
    $session = Read-GameWord 0x7be840
    if ($session -eq 0) { throw 'The multiplayer session table is not loaded.' }
    $statistics = Read-GameWord 0x7be83c
    $rules = Read-GameWord 0x7be838
    $teamMatch = $rules -and (Read-GameWord ($rules + 0x14)) -in @(1, 2)

    for ($slot = 0; $slot -lt 8; $slot++) {
        $actor = Read-GameWord ($actorTable + 4 * $slot)
        if ($actor -eq 0) { continue }
        $actorVTable = Read-GameWord $actor
        $controller = Read-GameWord ($actor + 0x16c)
        $motion = Read-GameWord ($actor + 0x170)
        $controllerClass = if ($controller) { Read-GameWord $controller } else { 0 }
        $motionClass = if ($motion) { Read-GameWord $motion } else { 0 }
        $flag118 = if ($controllerClass -eq 0x67d174) { (Read-GameWord ($controller + 0x118)) -band 0xff }
        $position = Read-GameWord ($actor + 0x44)
        $weaponSlot = Read-GameWord ($actor + 0x188)
        $weapon = if ($weaponSlot -lt 5) { Read-GameWord ($actor + 0x174 + 4 * $weaponSlot) }
        $emitter = if ($weapon) { Read-GameWord ($weapon + 0x1bc) }
        $emitterVTable = if ($emitter) { Read-GameWord $emitter }
        $team = if ($teamMatch) { Read-GameWord ($session + 0x38 + 0x40 * $slot) }

        [pscustomobject]@{
            Slot = $slot
            ActorSlot = Read-GameWord ($actor + 0x120)
            Local = (Read-GameWord ($session + 0x200)) -eq $slot
            SessionFlags = '{0:X2}' -f ((Read-GameWord ($session + 0x30 + 0x40 * $slot)) -band 0xff)
            ActorField140 = '{0:X8}' -f (Read-GameWord ($actor + 0x140))
            ControllerVTable = '{0:X8}' -f $controllerClass
            MotionVTable = '{0:X8}' -f $motionClass
            ControllerFlag118 = $flag118
            WeaponVTable = if ($weapon) { '{0:X8}' -f (Read-GameWord $weapon) }
            Ammo = if ($weapon) { Read-GameWord ($weapon + 0x144) }
            Health = Read-GameWord ($actor + 0x1a8)
            Team = if ($teamMatch -and $team -lt 2) { @('Red', 'Blue')[$team] }
            TeamScore = if ($teamMatch -and $team -lt 2 -and $statistics) {
                $teamScore = Read-GameWord ($statistics + 0x2a4 + 0xc * $team)
                [BitConverter]::ToInt32([BitConverter]::GetBytes($teamScore), 0)
            }
            Score = if ($statistics) {
                $score = Read-GameWord ($statistics + 0x50 * $slot + 0x40)
                [BitConverter]::ToInt32([BitConverter]::GetBytes($score), 0)
            }
            RosterRank = if ($statistics) {
                $rank = Read-GameWord ($statistics + 0x50 * $slot + 0x44)
                if ($rank -lt 8) { $rank + 1 }
            }
            ActorHitFunction = if ($actorVTable) { '{0:X8}' -f (Read-GameWord ($actorVTable + 0x44)) }
            EmitFunction = if ($emitterVTable) { '{0:X8}' -f (Read-GameWord ($emitterVTable + 0x10)) }
            MuzzleX = if ($weapon) { Read-GameFloat ($weapon + 0xcc) }
            MuzzleY = if ($weapon) { Read-GameFloat ($weapon + 0xd0) }
            MuzzleZ = if ($weapon) { Read-GameFloat ($weapon + 0xd4) }
            X = if ($position) { Read-GameFloat $position }
            Y = if ($position) { Read-GameFloat ($position + 4) }
            Z = if ($position) { Read-GameFloat ($position + 8) }
        }
    }
}
finally {
    [void][FireWarriorInspection]::CloseHandle($gameHandle)
}
