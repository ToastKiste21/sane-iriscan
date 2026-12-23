// Dekompiliert alle Funktionen in eine Datei. Argument: Ausgabepfad.
import ghidra.app.script.GhidraScript;
import ghidra.app.decompiler.*;
import ghidra.app.decompiler.parallel.*;
import ghidra.program.model.listing.*;
import java.io.*;
import java.util.*;
public class DekompiliereAlles extends GhidraScript {
  public void run() throws Exception {
    List<Function> fs = new ArrayList<>();
    for (Function f : currentProgram.getFunctionManager().getFunctions(true))
      if (!f.isThunk() && !f.getName().startsWith("jpg") && !f.getName().startsWith("SIJPG")) fs.add(f);
    DecompilerCallback<String> cb = new DecompilerCallback<String>(currentProgram, d -> {}) {
      public String process(DecompileResults r, ghidra.util.task.TaskMonitor m) {
        Function f = r.getFunction();
        String c = r.getDecompiledFunction() == null ? "// FEHLER " + r.getErrorMessage() : r.getDecompiledFunction().getC();
        return "\n//==== " + f.getName(true) + " @" + f.getEntryPoint() + "\n" + c;
      }
    };
    List<String> out = ParallelDecompiler.decompileFunctions(cb, fs, monitor);
    cb.dispose();
    Collections.sort(out);
    try (PrintWriter w = new PrintWriter(new FileWriter(getScriptArgs()[0]))) { for (String s : out) w.print(s); }
    println("Funktionen: " + out.size());
  }
}
