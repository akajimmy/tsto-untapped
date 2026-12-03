// FindCallers.java -- headless, read-only: for each argument (a hex address in libscorpio.so's image), every reference
// to it (direct calls, and data such as vtable slots) with the function it is in (2026-12-02). Output: one line per
// reference, "REF target <- from (type) in FUNCTION entry". Run through tools\ghidra\callers.ps1.
import ghidra.app.script.GhidraScript;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;
import ghidra.program.model.address.*;

public class FindCallers extends GhidraScript {
  @Override
  public void run() throws Exception {
    ReferenceManager rm = currentProgram.getReferenceManager();
    FunctionManager fm = currentProgram.getFunctionManager();
    Address base = currentProgram.getImageBase();
    for (String a : getScriptArgs()) {
      if (a.startsWith("ptr:")) {  // ptr:ADDR -- the 8-byte pointer stored at ADDR (e.g. a vtable slot), as an offset
        Address at = base.add(Long.decode(a.substring(4)));
        long v = getLong(at);
        Function f = fm.getFunctionAt(base.getNewAddress(v));
        println("REF " + a + " = 0x" + Long.toHexString(v - base.getOffset()) + (f == null ? "" : " " + f.getName()));
        continue;
      }
      long off = Long.decode(a);
      Address target = base.add(off);
      boolean any = false;
      for (Reference r : rm.getReferencesTo(target)) {
        Function f = fm.getFunctionContaining(r.getFromAddress());
        println("REF " + a + " <- " + r.getFromAddress() + " (" + r.getReferenceType() + ") in " +
                (f == null ? "?" : f.getName() + " " + f.getEntryPoint()));
        any = true;
      }
      if (!any) println("REF " + a + " no references (image base " + base + ")");
    }
  }
}
