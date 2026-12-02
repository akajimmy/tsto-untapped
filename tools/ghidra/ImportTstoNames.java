// ImportTstoNames.java -- Ghidra post-analysis script for libscorpio.so (local, 2026-12-02; BACKLOG decompilation
// pilot, step 2). Run by tools\ghidra\import.ps1 after the import; can be re-run from the Script Manager.
//
// Names functions from what is already known, so the decompiler shows names instead of FUN_ addresses:
//   1. tools\re_names.txt: ADDRESS NAME per line (image offsets; the program is imported at image base 0, so an
//      offset is the address).
//   2. The game's own log strings that hold a full C++ signature (__PRETTY_FUNCTION__ text such as
//      "virtual void EA::Nimble::Tracking::NimbleCppTrackerBase::onSetDefaultEnableState(bool, bool)"): a function
//      that references exactly one such string, and is still unnamed, gets that signature's qualified name.
// Never renames a function that already has a non-default name (from symbols, the demangler or an earlier run).
// Prints a summary line per source.
//@category TSTO

import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Data;
import ghidra.program.model.listing.DataIterator;
import ghidra.program.model.listing.Function;
import ghidra.program.model.symbol.Reference;
import ghidra.program.model.symbol.SourceType;

import java.io.File;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.util.HashMap;
import java.util.List;
import java.util.Map;
import java.util.regex.Matcher;
import java.util.regex.Pattern;

public class ImportTstoNames extends GhidraScript {

  private static boolean isDefault(Function f) {
    return f.getSymbol().getSource() == SourceType.DEFAULT || f.getName().startsWith("FUN_");
  }

  @Override
  protected void run() throws Exception {
    String namesPath = getScriptArgs().length > 0 ? getScriptArgs()[0] : null;
    if (namesPath == null) {
      File here = getSourceFile().getParentFile().getFile(false);
      namesPath = new File(here.getParentFile(), "re_names.txt").getPath();
    }
    importNameList(namesPath);
    nameFromSignatureStrings();
  }

  private void importNameList(String path) throws Exception {
    int named = 0, created = 0, kept = 0, bad = 0;
    List<String> lines = Files.readAllLines(new File(path).toPath(), StandardCharsets.UTF_8);
    for (String raw : lines) {
      String line = raw.split("#", 2)[0].trim();
      if (line.isEmpty()) continue;
      String[] parts = line.split("\\s+");
      if (parts.length < 2) { bad++; continue; }
      long off;
      try {
        off = Long.decode(parts[0]);
      } catch (NumberFormatException e) {
        bad++;
        continue;
      }
      Address a = currentProgram.getImageBase().add(off);
      Function f = getFunctionAt(a);
      if (f == null) {
        disassemble(a);
        f = createFunction(a, null);
        if (f == null) { bad++; continue; }
        created++;
      }
      if (!isDefault(f) && !f.getName().equals(parts[1])) {
        // A real symbol wins; keep ours as a label so it can still be searched.
        createLabel(a, parts[1], false, SourceType.USER_DEFINED);
        kept++;
        continue;
      }
      f.setName(parts[1], SourceType.USER_DEFINED);
      named++;
    }
    println(String.format("re_names.txt: %d functions named (%d created), %d already had a symbol (label added), %d lines skipped",
        named, created, kept, bad));
  }

  // "ret ns::Class::method(args)" with at least one "::" before the parenthesis.
  private static final Pattern SIG = Pattern.compile(
      "^(?:virtual |static )?[\\w:<>,*& ]*?\\b((?:[A-Za-z_]\\w*::)+~?[A-Za-z_]\\w*)\\s*\\([^)]*\\)(?: const)?$");

  private void nameFromSignatureStrings() throws Exception {
    Map<Function, String> found = new HashMap<>();
    Map<Function, Integer> count = new HashMap<>();
    int sigs = 0;
    DataIterator it = currentProgram.getListing().getDefinedData(true);
    while (it.hasNext() && !monitor.isCancelled()) {
      Data d = it.next();
      if (!d.hasStringValue()) continue;
      Object v = d.getValue();
      if (!(v instanceof String)) continue;
      String s = ((String) v).trim();
      if (s.length() < 8 || s.length() > 400) continue;
      Matcher m = SIG.matcher(s);
      if (!m.matches()) continue;
      sigs++;
      String qualified = m.group(1);
      for (Reference r : getReferencesTo(d.getAddress())) {
        Function f = getFunctionContaining(r.getFromAddress());
        if (f == null) continue;
        count.merge(f, 1, Integer::sum);
        found.put(f, qualified);
      }
    }
    int named = 0, ambiguous = 0, kept = 0;
    for (Map.Entry<Function, String> e : found.entrySet()) {
      Function f = e.getKey();
      if (count.get(f) != 1) { ambiguous++; continue; }
      if (!isDefault(f)) { kept++; continue; }
      String name = e.getValue().replace("::", "__").replace("~", "dtor_");
      try {
        f.setName(name, SourceType.ANALYSIS);
        named++;
      } catch (Exception ex) {
        // duplicate name: overloads with the same qualified name
        f.setName(name + "_" + f.getEntryPoint().toString(), SourceType.ANALYSIS);
        named++;
      }
    }
    println(String.format("signature strings: %d strings, %d functions named, %d referencing several (left), %d already named",
        sigs, named, ambiguous, kept));
  }
}
