// Apply the naming pass: out\names.csv (entry,name,module,how,summary; from tools/autoname.py) names each
// function and puts its module and summary in its plate comment; tools\names\*_globals.csv
// (address,name,summary) labels globals.
//   analyzeHeadless out\ghidra Bomberman -process bm95.exe -noanalysis -scriptPath tools
//       -postScript ApplyNames.java <repo root>
//@category BombermanPort
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.CodeUnit;
import ghidra.program.model.listing.Function;
import ghidra.program.model.symbol.SourceType;
import ghidra.program.model.symbol.Symbol;

import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.ArrayList;
import java.util.List;

public class ApplyNames extends GhidraScript {

    /** One CSV line, honouring double-quoted fields. */
    private static List<String> split(String line) {
        List<String> out = new ArrayList<>();
        StringBuilder cur = new StringBuilder();
        boolean quoted = false;
        for (int i = 0; i < line.length(); i++) {
            char c = line.charAt(i);
            if (quoted) {
                if (c == '"' && i + 1 < line.length() && line.charAt(i + 1) == '"') { cur.append('"'); i++; }
                else if (c == '"') quoted = false;
                else cur.append(c);
            } else if (c == '"') quoted = true;
            else if (c == ',') { out.add(cur.toString()); cur.setLength(0); }
            else cur.append(c);
        }
        out.add(cur.toString());
        return out;
    }

    @Override
    public void run() throws Exception {
        File root = new File(getScriptArgs()[0]);
        int named = 0, failed = 0, globals = 0;
        List<String> lines = Files.readAllLines(new File(root, "out/names.csv").toPath(), StandardCharsets.UTF_8);
        for (String line : lines.subList(1, lines.size())) {
            List<String> f = split(line);
            if (f.size() < 5) continue;
            Function fn = getFunctionAt(toAddr(Long.parseLong(f.get(0), 16)));
            if (fn == null) continue;
            String name = f.get(1), module = f.get(2), how = f.get(3), summary = f.get(4);
            if (!name.isEmpty()) {
                try { fn.setName(name, SourceType.USER_DEFINED); named++; }
                catch (Exception e) {
                    try { fn.setName(name + "_" + f.get(0), SourceType.USER_DEFINED); named++; }
                    catch (Exception e2) { failed++; }
                }
            }
            StringBuilder c = new StringBuilder();
            if (!module.isEmpty()) c.append("module ").append(module);
            if (!how.isEmpty()) c.append(c.length() > 0 ? "; " : "").append("named by ").append(how);
            if (!summary.isEmpty()) c.append("\n").append(summary);
            if (c.length() > 0) fn.setComment(c.toString());
        }
        File[] gl = new File(root, "tools/names").listFiles((d, n) -> n.endsWith("_globals.csv"));
        // seed_globals.csv (by hand) first, and it may rename a reading batch's label; otherwise first wins
        if (gl != null) java.util.Arrays.sort(gl, (x, y) -> x.getName().startsWith("seed") ? -1
            : y.getName().startsWith("seed") ? 1 : x.getName().compareTo(y.getName()));
        if (gl != null) for (File g : gl) {
            boolean seed = g.getName().startsWith("seed");
            List<String> gls = Files.readAllLines(g.toPath(), StandardCharsets.UTF_8);
            for (String line : gls.subList(1, gls.size())) {
                List<String> f = split(line);
                if (f.size() < 2 || f.get(0).isEmpty()) continue;
                try {
                    Address a = toAddr(Long.parseLong(f.get(0).replace("0x", ""), 16));
                    Symbol s = getSymbolAt(a);
                    if (s != null && s.getSource() == SourceType.USER_DEFINED) {
                        if (!seed || s.getName().equals(f.get(1))) continue;
                        s.setName(f.get(1), SourceType.USER_DEFINED);
                        if (f.size() > 2 && !f.get(2).isEmpty()) setEOLComment(a, f.get(2));
                        globals++;
                        continue;
                    }
                    createLabel(a, f.get(1), true, SourceType.USER_DEFINED);
                    if (f.size() > 2 && !f.get(2).isEmpty()) setEOLComment(a, f.get(2));
                    globals++;
                } catch (Exception e) { /* a bad row: skip */ }
            }
        }
        println("ApplyNames: " + named + " functions named (" + failed + " refused), " + globals + " globals labelled");
    }
}
