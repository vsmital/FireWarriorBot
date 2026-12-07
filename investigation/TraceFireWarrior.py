# Run with Ghidra's Headless Analyzer after importing FireWarrior.exe.
# @category Fire Warrior

from ghidra.app.decompiler import DecompInterface
from jarray import array


def find_text(text):
    memory = currentProgram.getMemory()
    pattern = array([ord(character) for character in text], 'b')
    address = memory.getMinAddress()
    while address and not monitor.isCancelled():
        match = memory.findBytes(address, pattern, None, True, monitor)
        if match is None:
            break
        yield match
        address = match.next()


def trace(report):
    markers = (
        'sDescriptorAIPlayer', 'sDescriptorMultiplayerActors',
        'sDescriptorMultiplayerSpawnPoint', 'More than one actor with player AI',
        'No player actor found', 'Player actor team MUST be set to FRIENDLY',
        'DeathmatchTicker', 'cAISergeant.cpp', 'cSenses.cpp',
        'ReadyRoom', '.?AVcAIPlayer@@', '.?AVcMPSpawnPoint@@',
        '.?AVcGUIScreenMPReadyRoom@@', '.?AVcAIMultiPlayer@@',
        '.?AVcMotionModelLocalPlayer@@', '.?AVcMotionModelRemotePlayer@@',
    )
    if len(getScriptArgs()) > 1:
        markers = tuple(getScriptArgs()[1:])
    functions = set()
    for marker in markers:
        if marker.startswith(('@', '+', '~')):
            address = toAddr(marker[1:])
            function = getFunctionContaining(address)
            if function is None and marker.startswith('+') and disassemble(address):
                function = createFunction(address, None)
            report.write('%s %s\n' % (address, function or 'no containing function'))
            if function:
                functions.add(function.getEntryPoint())
                if marker.startswith('~'):
                    for instruction in currentProgram.getListing().getInstructions(function.getBody(), True):
                        report.write('  %s %s\n' % (instruction.getAddress(), instruction))
            continue
        for address in find_text(marker):
            report.write('%s %s\n' % (address, marker))
            target = address.subtract(8) if marker.startswith('.?AV') else address
            for ref in getReferencesTo(target):
                source = ref.getFromAddress()
                function = getFunctionContaining(source)
                report.write('  %s %s\n' % (source, function or ref.getReferenceType()))
                if function:
                    functions.add(function.getEntryPoint())
                else:
                    for indirect in getReferencesTo(source):
                        caller = getFunctionContaining(indirect.getFromAddress())
                        if caller:
                            report.write('    %s %s\n' % (indirect.getFromAddress(), caller))
                            functions.add(caller.getEntryPoint())
    report.flush()

    decompiler = DecompInterface()
    try:
        decompiler.openProgram(currentProgram)
        for address in sorted(functions):
            function = getFunctionAt(address)
            result = decompiler.decompileFunction(function, 25, monitor)
            report.write('\n=== %s %s ===\n' % (address, function))
            for ref in getReferencesTo(address):
                caller = getFunctionContaining(ref.getFromAddress())
                report.write('  referenced by %s %s\n' % (ref.getFromAddress(), caller or 'data'))
            if result.decompileCompleted():
                report.write(result.getDecompiledFunction().getC())
            else:
                report.write(result.getErrorMessage())
    finally:
        decompiler.dispose()


with open(getScriptArgs()[0], 'wb') as report:
    trace(report)
