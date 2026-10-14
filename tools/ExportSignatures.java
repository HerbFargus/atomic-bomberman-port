// Write every function's recovered signature to out\signatures.csv for tools/gen_api.py:
// entry,name,convention,return,return_storage,params  (params: type@storage separated by ';').
//@category BombermanPort
import ghidra.app.script.GhidraScript;
import ghidra.program.model.listing.Function;
import ghidra.program.model.listing.Parameter;

import java.io.PrintWriter;

public class ExportSignatures extends GhidraScript {
    @Override
    public void run() throws Exception {
        String path = getScriptArgs()[0];
        int n = 0;
        try (PrintWriter out = new PrintWriter(path, "UTF-8")) {
            out.println("entry,name,convention,return,return_storage,params");
            for (Function f : currentProgram.getFunctionManager().getFunctions(true)) {
                if (f.isExternal()) continue;
                Parameter ret = f.getReturn();
                StringBuilder ps = new StringBuilder();
                for (Parameter p : f.getParameters()) {
                    if (ps.length() > 0) ps.append(';');
                    ps.append(p.getDataType().getName().replace(',', ' ').replace(';', ' ')).append('@')
                      .append(p.getVariableStorage().toString().replace(',', ' '));
                }
                out.printf("%x,%s,%s,%s,%s,%s%n", f.getEntryPoint().getOffset(), f.getName(),
                    f.getCallingConventionName(), ret.getDataType().getName().replace(',', ' '),
                    ret.getVariableStorage().toString().replace(',', ' '), ps);
                n++;
            }
        }
        println("ExportSignatures: " + n + " -> " + path);
    }
}
