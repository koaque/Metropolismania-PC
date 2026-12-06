// Sets the gp register to one value over the whole program before analysis, so gp-relative loads and stores of an IOP module (a raw
// image at its load base) resolve to its variables. Script args: <gp value, hex>. Used as a -preScript for the stripped IOP modules.
// @category PS2Recomp

import ghidra.app.script.GhidraScript;
import ghidra.program.model.lang.Register;
import ghidra.program.model.listing.ProgramContext;
import ghidra.program.model.mem.MemoryBlock;

import java.math.BigInteger;

public class SetGp extends GhidraScript {

    @Override
    public void run() throws Exception {
        String[] args = getScriptArgs();
        if (args.length < 1) {
            printerr("SetGp: usage: <gp value>");
            return;
        }
        BigInteger value = new BigInteger(args[0].replaceFirst("^0[xX]", ""), 16);
        ProgramContext context = currentProgram.getProgramContext();
        Register gp = context.getRegister("gp");
        for (MemoryBlock block : currentProgram.getMemory().getBlocks()) {
            context.setValue(gp, block.getStart(), block.getEnd(), value);
        }
        println("SetGp: gp = 0x" + value.toString(16));
    }
}
