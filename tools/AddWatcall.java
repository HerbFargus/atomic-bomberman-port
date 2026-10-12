// Register Watcom's register calling convention (__watcall) with the program as a compiler-spec
// extension, so functions can be switched to it. BM95.EXE is Watcom C: the first four integer
// arguments go in EAX, EDX, EBX, ECX, the rest on the stack (the callee pops them), the result comes
// back in EAX, and every register but EAX is preserved. Watcom's EDX:EAX slot for 8-byte results is
// left out: the game never returns 64-bit values, and with it Ghidra reads EDX as a result everywhere.
// Run it before analysis (analyzeHeadless -preScript).
//@category BombermanPort
import ghidra.app.script.GhidraScript;
import ghidra.program.database.SpecExtension;

public class AddWatcall extends GhidraScript {
    static final String XML =
        "<prototype name=\"__watcall\" extrapop=\"unknown\" stackshift=\"4\">\n" +
        "  <input>\n" +
        "    <pentry minsize=\"1\" maxsize=\"4\"><register name=\"EAX\"/></pentry>\n" +
        "    <pentry minsize=\"1\" maxsize=\"4\"><register name=\"EDX\"/></pentry>\n" +
        "    <pentry minsize=\"1\" maxsize=\"4\"><register name=\"EBX\"/></pentry>\n" +
        "    <pentry minsize=\"1\" maxsize=\"4\"><register name=\"ECX\"/></pentry>\n" +
        "    <pentry minsize=\"1\" maxsize=\"500\" align=\"4\"><addr offset=\"4\" space=\"stack\"/></pentry>\n" +
        "  </input>\n" +
        "  <output>\n" +
        "    <pentry minsize=\"4\" maxsize=\"10\" metatype=\"float\"><register name=\"ST0\"/></pentry>\n" +
        "    <pentry minsize=\"1\" maxsize=\"4\"><register name=\"EAX\"/></pentry>\n" +
        "  </output>\n" +
        "  <unaffected>\n" +
        "    <register name=\"EBX\"/><register name=\"ECX\"/><register name=\"EDX\"/>\n" +
        "    <register name=\"ESI\"/><register name=\"EDI\"/><register name=\"EBP\"/>\n" +
        "    <register name=\"ESP\"/><register name=\"DF\"/>\n" +
        "  </unaffected>\n" +
        "</prototype>\n";

    @Override
    public void run() throws Exception {
        new SpecExtension(currentProgram).addReplaceCompilerSpecExtension(XML, monitor);
        println("AddWatcall: __watcall registered");
    }
}
