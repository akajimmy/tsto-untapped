// FindStringRefs.java -- headless, read-only: for each argument, the defined strings containing it and the functions
// that reference them (2026-12-02). Output: one line per reference, "STR addr text | ref addr in FUNCTION entry".
// Run through tools\ghidra\strrefs.ps1.
import ghidra.app.script.GhidraScript;
import ghidra.program.model.listing.*;
import ghidra.program.model.symbol.*;
import ghidra.program.model.address.*;

public class FindStringRefs extends GhidraScript {
  @Override
  public void run() throws Exception {
    String[] args = getScriptArgs();
    Listing listing = currentProgram.getListing();
    ReferenceManager rm = currentProgram.getReferenceManager();
    FunctionManager fm = currentProgram.getFunctionManager();
    for (Data d : listing.getDefinedData(true)) {
      if (monitor.isCancelled()) break;
      if (!d.hasStringValue()) continue;
      Object v = d.getValue();
      if (v == null) continue;
      String s = v.toString();
      for (String a : args) {
        if (!s.contains(a)) continue;
        Address at = d.getAddress();
        String text = s.length() > 120 ? s.substring(0, 120) : s;
        boolean any = false;
        for (Reference r : rm.getReferencesTo(at)) {
          Function f = fm.getFunctionContaining(r.getFromAddress());
          println("STR " + at + " " + text + " | ref " + r.getFromAddress() + " in " +
                  (f == null ? "?" : f.getName() + " " + f.getEntryPoint()));
          any = true;
        }
        if (!any) println("STR " + at + " " + text + " | no references");
      }
    }
  }
}
