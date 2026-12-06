// Writes every function's instructions (address, instruction, the names its operands refer to) to <out file>, one block per function,
// in address order. A reading aid for the stripped IOP modules: it is derived from the game's disc, so it stays in work/ and is never
// committed (AGENTS.md rule 8). Read-only. Script args: <out file>
// @category PS2Recomp

import ghidra.app.script.GhidraScript;
import ghidra.program.model.address.Address;
import ghidra.program.model.listing.Function;
import ghidra.program.model.listing.Instruction;
import ghidra.program.model.listing.InstructionIterator;
import ghidra.program.model.symbol.Reference;
import ghidra.program.model.symbol.Symbol;

import java.io.File;
import java.io.PrintWriter;

public class DumpListing extends GhidraScript {

    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        if (args.length < 1) {
            printerr("DumpListing: usage: <out file>");
            return;
        }
        int functions = 0;
        try (PrintWriter out = new PrintWriter(new File(args[0]), "UTF-8")) {
            for (Function func : currentProgram.getFunctionManager().getFunctions(true)) {
                if (monitor.isCancelled()) {
                    break;
                }
                ++functions;
                long size = func.getBody().getNumAddresses();
                out.println();
                out.println("== " + func.getName() + " @ 0x" + func.getEntryPoint() + " (" + size + " bytes)");
                InstructionIterator it = currentProgram.getListing().getInstructions(func.getBody(), true);
                while (it.hasNext()) {
                    Instruction insn = it.next();
                    Address at = insn.getAddress();
                    Symbol label = currentProgram.getSymbolTable().getPrimarySymbol(at);
                    if (label != null && !at.equals(func.getEntryPoint())) {
                        out.println("  " + label.getName() + ":");
                    }
                    StringBuilder line = new StringBuilder();
                    line.append(String.format("    %s  %-28s", at, insn.toString()));
                    StringBuilder refs = new StringBuilder();
                    for (Reference ref : insn.getReferencesFrom()) {
                        Address to = ref.getToAddress();
                        if (!to.isMemoryAddress()) {
                            continue;
                        }
                        Symbol s = currentProgram.getSymbolTable().getPrimarySymbol(to);
                        refs.append(refs.length() == 0 ? " ; " : ", ");
                        refs.append(s != null ? s.getName() + "=" : "").append("0x").append(to);
                    }
                    out.println(line.toString() + refs);
                }
            }
        }
        println("DumpListing: " + functions + " function(s) to " + args[0]);
    }
}
