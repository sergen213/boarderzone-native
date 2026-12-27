// Ghidra headless post-script. Private reference material only; not a build input.
import java.io.BufferedOutputStream;
import java.io.IOException;
import java.nio.charset.StandardCharsets;
import java.nio.file.Files;
import java.nio.file.Path;
import java.nio.file.StandardCopyOption;
import java.util.ArrayList;
import java.util.StringJoiner;

import ghidra.app.decompiler.DecompInterface;
import ghidra.app.script.GhidraScript;
import ghidra.program.model.listing.Function;

public class RecoverFunctions extends GhidraScript {
    private String bodyRanges(Function function) {
        var ranges = new StringJoiner(",");
        for (var range : function.getBody().getAddressRanges()) {
            ranges.add("%08x-%08x".formatted(range.getMinAddress().getOffset(),
                                          range.getMaxAddress().getOffset()));
        }
        return ranges.toString();
    }

    // A separate, unanalysed import for starts missed by independent discovery.
    // Never split an existing instruction or force overlapping function bodies.
    private Iterable<Function> seededFunctions(Path startList) throws Exception {
        var functions = new ArrayList<Function>();
        for (String startAddress : Files.readAllLines(startList)) {
            monitor.checkCancelled();
            var entry = toAddr(Long.decode(startAddress));
            var function = getFunctionAt(entry);
            if (function == null && getFunctionContaining(entry) == null) {
                var containingInstruction = getInstructionContaining(entry);
                if (containingInstruction == null) {
                    disassemble(entry);
                }
                if (getInstructionAt(entry) != null) {
                    function = createFunction(entry, null);
                }
            }
            if (function != null) {
                functions.add(function);
            }
        }
        return functions;
    }

    @Override
    protected void run() throws Exception {
        String imageHash = currentProgram.getExecutableSHA256().toLowerCase();
        Path outputDirectory = Path.of(getScriptArgs()[0]);
        Path indexPath = outputDirectory.resolve(imageHash + ".tsv");
        Path pendingIndex = outputDirectory.resolve(imageHash + ".tmp");
        if (Files.exists(indexPath)) {
            throw new IOException("Result already exists for " + imageHash);
        }
        Iterable<Function> functions = getScriptArgs().length == 1
            ? currentProgram.getFunctionManager().getFunctions(true)
            : seededFunctions(outputDirectory.resolve(imageHash + ".starts"));
        var decompiler = new DecompInterface();
        long textByteOffset = 0;
        try (var indexWriter = Files.newBufferedWriter(pendingIndex);
             var textWriter = new BufferedOutputStream(Files.newOutputStream(outputDirectory.resolve(imageHash + ".txt")))) {
            if (!decompiler.openProgram(currentProgram)) {
                throw new IOException(decompiler.getLastMessage());
            }
            indexWriter.write("sha256\taddress\tstatus\toffset\tsize\tranges\tname\n");
            for (var function : functions) {
                monitor.checkCancelled();
                var result = decompiler.decompileFunction(function, 30, monitor);
                var decompiledFunction = result.decompileCompleted() ? result.getDecompiledFunction() : null;
                String source = decompiledFunction == null ? "" : decompiledFunction.getC();
                String diagnostic = result.getErrorMessage();
                boolean hasDiagnostic = diagnostic != null && !diagnostic.isBlank();
                String status = source.isBlank() ? "failed" :
                    hasDiagnostic || source.contains("WARNING:") ? "warning" : "rendered";
                byte[] recordBytes = (hasDiagnostic ? diagnostic + "\n" + source : source).getBytes(StandardCharsets.UTF_8);
                textWriter.write(recordBytes);
                indexWriter.write("%s\t0x%08x\t%s\t%d\t%d\t%s\t%s\n".formatted(imageHash,
                    function.getEntryPoint().getOffset(), status, textByteOffset, recordBytes.length,
                    bodyRanges(function), function.getName().replaceAll("[\\t\\r\\n]", " ")));
                textByteOffset += recordBytes.length;
            }
        } finally {
            decompiler.dispose();
        }
        Files.move(pendingIndex, indexPath, StandardCopyOption.ATOMIC_MOVE);
    }
}
