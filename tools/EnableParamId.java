// Turn on the Decompiler Parameter ID analyser, so parameters are recovered with __watcall
// (it is off by default). Run as a -preScript, after ApplyModules has set the conventions.
//@category BombermanPort
import ghidra.app.script.GhidraScript;

public class EnableParamId extends GhidraScript {
    @Override
    public void run() throws Exception {
        setAnalysisOption(currentProgram, "Decompiler Parameter ID", "true");
        println("EnableParamId: on");
    }
}
