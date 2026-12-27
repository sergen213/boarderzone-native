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
    private Iterable<Function> seededFunctions(Path seeds) throws Exception {
        var functions = new ArrayList<Function>();
        for (String line : Files.readAllLines(seeds)) {
            monitor.checkCancelled();
            var address = toAddr(Long.decode(line));
            var function = getFunctionAt(address);
            if (function == null && getFunctionContaining(address) == null) {
                var instruction = getInstructionContaining(address);
                if (instruction == null) {
                    disassemble(address);
                }
                if (getInstructionAt(address) != null) {
                    function = createFunction(address, null);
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
        String digest = currentProgram.getExecutableSHA256().toLowerCase();
        Path root = Path.of(getScriptArgs()[0]);
        Path index = root.resolve(digest + ".tsv");
        Path pending = root.resolve(digest + ".tmp");
        if (Files.exists(index)) {
            throw new IOException("Result already exists for " + digest);
        }
        Iterable<Function> functions = getScriptArgs().length == 1
            ? currentProgram.getFunctionManager().getFunctions(true)
            : seededFunctions(root.resolve(digest + ".starts"));
        var decompiler = new DecompInterface();
        long offset = 0;
        try (var out = Files.newBufferedWriter(pending);
             var text = new BufferedOutputStream(Files.newOutputStream(root.resolve(digest + ".txt")))) {
            if (!decompiler.openProgram(currentProgram)) {
                throw new IOException(decompiler.getLastMessage());
            }
            out.write("sha256\taddress\tstatus\toffset\tsize\tranges\tname\n");
            for (var function : functions) {
                monitor.checkCancelled();
                var result = decompiler.decompileFunction(function, 30, monitor);
                var code = result.decompileCompleted() ? result.getDecompiledFunction() : null;
                String source = code == null ? "" : code.getC();
                String message = result.getErrorMessage();
                boolean diagnostic = message != null && !message.isBlank();
                String status = source.isBlank() ? "failed" :
                    diagnostic || source.contains("WARNING:") ? "warning" : "rendered";
                byte[] bytes = (diagnostic ? message + "\n" + source : source).getBytes(StandardCharsets.UTF_8);
                text.write(bytes);
                out.write("%s\t0x%08x\t%s\t%d\t%d\t%s\t%s\n".formatted(digest,
                    function.getEntryPoint().getOffset(), status, offset, bytes.length,
                    bodyRanges(function), function.getName().replaceAll("[\\t\\r\\n]", " ")));
                offset += bytes.length;
            }
        } finally {
            decompiler.dispose();
        }
        Files.move(pending, index, StandardCopyOption.ATOMIC_MOVE);
    }
}
