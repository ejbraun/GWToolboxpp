//@category GWToolbox
import java.io.PrintWriter;
import java.nio.file.Files;
import java.nio.file.Path;

import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.AddressRange;
import ghidra.program.model.listing.Function;

public class ExportGwcaRanges extends GhidraScript {
    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        if (args.length != 2) throw new IllegalArgumentException("Expected handler addresses and output TSV");
        int discovered = 0;
        for (String line : Files.readAllLines(Path.of(args[0]))) {
            var entry = toAddr(Long.parseLong(line.trim(), 16));
            if (getFunctionAt(entry) != null) continue;
            if (getFunctionContaining(entry) != null || !currentProgram.getMemory().getBlock(entry).isExecute())
                throw new IllegalArgumentException("Unexpected handler address " + entry);
            // Header-only packets often use short handlers without a frame pointer.
            if (getInstructionAt(entry) == null) disassemble(entry);
            if (createFunction(entry, null) == null)
                throw new IllegalStateException("Could not disassemble handler " + entry);
            ++discovered;
        }
        println("Additional packet functions from registration tables " + discovered);
        try (var out = new PrintWriter(args[1])) {
            out.println("entry\tname\tranges");
            for (Function function : currentProgram.getFunctionManager().getFunctions(true)) {
                if (function.isExternal()) continue;
                var ranges = new StringBuilder();
                for (AddressRange range : function.getBody().getAddressRanges()) {
                    if (ranges.length() != 0) ranges.append(",");
                    ranges.append(range.getMinAddress()).append(":").append(range.getLength());
                }
                out.println(function.getEntryPoint() + "\t" + function.getName() + "\t" + ranges);
            }
        }
    }
}
