// ExportDecomp.java -- write Ghidra's decompile of chosen functions to files, with size figures (2026-12-02, BACKLOG
// decompilation pilot step 4). Run by tools\ghidra\decomp.ps1.
// Arguments: OUTDIR DEPTH ADDR [ADDR ...]   (ADDR hex, image base 0 = CODE-MAP offsets; DEPTH 0 = only these,
// 1 = also every function they call directly, and so on).
// Output: OUTDIR\ADDR_NAME.c per function and OUTDIR\summary.tsv: address, name, depth, instructions, bytes,
// direct callees, decompiled lines, decompile ms, ok.
//@category TSTO

import ghidra.app.decompiler.DecompInterface;
import ghidra.app.decompiler.DecompileResults;
import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Function;
import ghidra.program.model.listing.Instruction;
import ghidra.program.model.listing.InstructionIterator;

import java.io.File;
import java.io.PrintWriter;
import java.nio.charset.StandardCharsets;
import java.util.*;

public class ExportDecomp extends GhidraScript {
    @Override
    public void run() throws Exception {
        String[] a = getScriptArgs();
        if (a.length < 3) { printerr("usage: OUTDIR DEPTH ADDR..."); return; }
        File out = new File(a[0]);
        out.mkdirs();
        int maxDepth = Integer.parseInt(a[1]);

        Map<Function, Integer> depth = new LinkedHashMap<>();
        Deque<Function> queue = new ArrayDeque<>();
        for (int i = 2; i < a.length; i++) {
            Address ad = toAddr(Long.decode(a[i].startsWith("0x") ? a[i] : "0x" + a[i]));
            Function f = getFunctionAt(ad);
            if (f == null) f = createFunction(ad, null);
            if (f == null) { printerr("no function at " + ad); continue; }
            if (!depth.containsKey(f)) { depth.put(f, 0); queue.add(f); }
        }
        while (!queue.isEmpty()) {
            Function f = queue.poll();
            int d = depth.get(f);
            if (d >= maxDepth) continue;
            for (Function c : f.getCalledFunctions(monitor)) {
                if (c.isExternal() || c.isThunk() || depth.containsKey(c)) continue;
                depth.put(c, d + 1);
                queue.add(c);
            }
        }

        DecompInterface dec = new DecompInterface();
        dec.openProgram(currentProgram);
        try (PrintWriter sum = new PrintWriter(new File(out, "summary.tsv"), StandardCharsets.UTF_8)) {
            sum.println("address\tname\tdepth\tinstructions\tbytes\tcallees\tlines\tms\tok");
            int n = 0;
            for (Map.Entry<Function, Integer> e : depth.entrySet()) {
                Function f = e.getKey();
                int insns = 0;
                InstructionIterator it = currentProgram.getListing().getInstructions(f.getBody(), true);
                while (it.hasNext()) { it.next(); insns++; }
                long t0 = System.currentTimeMillis();
                DecompileResults r = dec.decompileFunction(f, 300, monitor);
                long ms = System.currentTimeMillis() - t0;
                boolean ok = r != null && r.decompileCompleted();
                String c = ok ? r.getDecompiledFunction().getC() : ("// decompile failed: " + (r == null ? "null" : r.getErrorMessage()) + "\n");
                int lines = c.split("\n", -1).length;
                String addr = String.format("0x%x", f.getEntryPoint().getOffset());
                String safe = f.getName().replaceAll("[^A-Za-z0-9_]", "_");
                if (safe.length() > 80) safe = safe.substring(0, 80);
                try (PrintWriter w = new PrintWriter(new File(out, addr + "_" + safe + ".c"), StandardCharsets.UTF_8)) {
                    w.println("// " + addr + " " + f.getName(true) + "  depth " + e.getValue() + ", " + insns + " instructions");
                    w.print(c);
                }
                sum.println(addr + "\t" + f.getName(true) + "\t" + e.getValue() + "\t" + insns + "\t" + f.getBody().getNumAddresses()
                    + "\t" + f.getCalledFunctions(monitor).size() + "\t" + lines + "\t" + ms + "\t" + (ok ? 1 : 0));
                n++;
                if (n % 25 == 0) println("exported " + n + " of " + depth.size());
            }
            println("exported " + n + " functions to " + out);
        } finally {
            dec.dispose();
        }
    }
}
