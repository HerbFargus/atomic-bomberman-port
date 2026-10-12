// Apply out\modules.csv: every function gets Watcom's __watcall convention (or __cdecl when its
// callers clean the stack, as Watcom's varargs functions do), a name <module>_<addr> unless it has a
// real one, and a plate comment with the module and how it was assigned.
//   analyzeHeadless out\ghidra Bomberman -process bm95.exe -noanalysis -scriptPath tools
//       -postScript ApplyModules.java out\modules.csv
//@category BombermanPort
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Function;
import ghidra.program.model.listing.Instruction;
import ghidra.program.model.symbol.Reference;
import ghidra.program.model.symbol.SourceType;

import java.nio.file.Files;
import java.nio.file.Paths;
import java.util.List;

public class ApplyModules extends GhidraScript {

    /** Do the callers of f pop its arguments (add esp,N right after the call)? */
    private boolean callerCleans(Function f) {
        int pops = 0, calls = 0;
        for (Reference r : getReferencesTo(f.getEntryPoint())) {
            if (!r.getReferenceType().isCall()) continue;
            Instruction call = getInstructionAt(r.getFromAddress());
            if (call == null) continue;
            calls++;
            Instruction next = call.getNext();
            if (next != null && next.getMnemonicString().equals("ADD")
                    && next.getDefaultOperandRepresentation(0).equals("ESP")) pops++;
        }
        return calls > 0 && pops * 2 > calls;
    }

    @Override
    public void run() throws Exception {
        List<String> lines = Files.readAllLines(Paths.get(getScriptArgs()[0]));
        int watcom = 0, cdecl = 0, named = 0;
        for (String line : lines.subList(1, lines.size())) {
            String[] f = line.split(",", -1);
            Address a = toAddr(Long.parseLong(f[0], 16));
            Function fn = getFunctionAt(a);
            if (fn == null) continue;
            String module = f[3], how = f[4];
            if (callerCleans(fn)) { fn.setCallingConvention("__cdecl"); cdecl++; }
            else { fn.setCallingConvention("__watcall"); watcom++; }
            String hint = f[5];
            // a lone debug-message prefix that reads like a function name ("you_getinput", "soundInit")
            if (hint.matches("[a-z][a-z0-9]*(_[A-Za-z0-9_]+|[A-Z][A-Za-z0-9]*)") && fn.getName().startsWith("FUN_")) {
                fn.setName(hint, SourceType.ANALYSIS);
                named++;
            }
            if (!module.isEmpty()) {
                String stem = module.replace(".c", "");
                if (fn.getName().startsWith("FUN_")) {
                    fn.setName(stem + "_" + f[0], SourceType.ANALYSIS);
                    named++;
                }
                fn.setComment("module " + module + " (" + how + ")");
            }
        }
        println("ApplyModules: " + watcom + " __watcall, " + cdecl + " __cdecl, " + named + " named by module");
    }
}
