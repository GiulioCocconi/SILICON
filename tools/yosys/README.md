# SILICON RTLIL import boundary

`elaborateHierarchy` accepts raw Yosys JSON. It runs `silicon_legalize` after
hierarchy/muxpack and writes **SILICON-legalized Yosys JSON** for
`deserialize`. Direct `deserialize` callers must supply that legalized form.
`readVerilog` resolves parameterized module instances while the frontend AST is
available, lowers processes, and then returns raw JSON. `serialize` also emits
raw Yosys cells and may need legalization before import.

The ordered entry point runs:

1. `tribuf`: infer separate tri-state buffers from z-selected muxes for all input sources.
   `silicon_pmux_bmux`, `silicon_eq_decoder`: recognize mux and decoder patterns.
2. `pmuxtree`, `delete t:$scopeinfo`, `opt -nosdff`, `memory_share -nosat -nowiden`,
   `memory_dff` for read-only memories: Yosys preparation.
3. `silicon_memrd_address`, `silicon_memory_lower`: legalize ROMs and writable RAMs.
4. `silicon_logic`, `silicon_compare`, `silicon_shift`: normalize expressions, including
   narrowing logical and reduction results to one bit.
5. Selective `simplemap` of scalar bitwise operators, `extract_fa`,
   SILICON `techmap`, `opt_clean`.
6. `silicon_gates`, `silicon_mux`: fold scalar AND/OR trees into reductions, combine
   compatible mux trees, and compact repeated mux choices.
7. `silicon_validate`: reject unsupported cells before `write_json`.

The expression passes only touch selected cells. Each changes raw cells to a
canonical type once; a second invocation leaves those cells unchanged.

## Canonical cells

The importer accepts `$and`, `$or`, `$xor`, `$not`, `$tribuf`, `$_NAND_`, `$_NOR_`,
`$pos`, `$add`, `$sub`, `$neg`, `$mux`, `$bmux`, `$demux`, scalar zero-reset
`$adffe`, declared module instances, and the existing
`SILICON_*` technology cells listed in `cells.hpp`, including `SILICON_MEMORY`.
Native `$mul`, `$div`, `$mod`, `$dff`, `$dffsr`, `$dffsre`, and supported `$dlatch`
cells are converted to technology cells before this boundary and are rejected by
both `silicon_validate` and the direct importer if they remain. Native `$add` and
`$sub` still reach the importer when their geometry is not covered by technology
mapping; both sign extend only when both operands are signed and truncate the
result to the output width. Vector `$adffe` cells map to
`SILICON_PIPO`; only scalar zero-reset `$adffe` cells reach the native handler.

`$neg` cells map directly to the two's-complement `Complementer` component,
which also exports as `$neg`. Zero-minus-operand `$sub` cells are lowered to
`$neg` by the technology map, sign extending only when both subtraction operands
are signed. Negation operands are sign or zero extended, or truncated, to the
output width before negation.

`$mul` maps to `SILICON_MULTIPLIER`; `$div` and `$mod` map to the `div` and
`mod` outputs of `SILICON_DIVIDER`, whose inputs are `A` and `B`. Like
`SILICON_ADDER`, these technology
cells use `WIDTH` and a single `SIGNED` parameter and have behavioral,
black-box, and export mappings in `silicon_cells.v`. `SILICON_ADDER` requires
`SIGNED=0`, matching the unsigned adder component. They round-trip directly
to the `Multiplier` and `Divider` components. Both components expose `size`, `delay`, and
`signed` properties. All component buses have `size` bits; multiplication keeps
the low bits and signed division truncates toward zero. Division by zero drives
unknown outputs. Import extends operands to the widest input/output width,
using sign extension only when both inputs are signed, then truncates the result.

Declared module instances may omit unused output ports or connect them to empty
arrays. Each unused output receives a private bus at its declared width. Inputs
are required, and connected ports retain width and driver-ownership validation.

Additional expression contracts:

- `$tribuf`: `WIDTH` equals the width of `A` and `Y`; `EN` is one active-high
  enable bit. It maps to `TriBufferGate`, with zero default delay and high-impedance
  output while disabled.
- `SILICON_LOGIC`: `MODE` 0/1/2 means AND/OR/NOT of whole-operand truth
  values. `A_WIDTH` and, for binary modes, `B_WIDTH` equal port widths. `Y`
  is one bit. Wider raw results are zero-filled by RTLIL connections. Logical AND
  reduces each wider operand to one bit before the scalar AND. Logical OR packs
  vector operands into an OR reduction when they fit one bus. Logical NOT of a
  vector uses a NOR reduction.
- `SILICON_COMPARE`: `WIDTH` equals both input port widths; `MODE` 0..4 means
  EQ/LT/LE/GT/GE; `SIGNED` is 0 or 1; `Y` is one bit. Inputs are already
  sign or zero extended according to Yosys semantics. Wider results are
  zero-filled by RTLIL connections. Raw `$ne` comparisons use EQ followed by
  a one-bit NOT, with any upper result bits still zero-filled.
- `SILICON_SHIFT`: `WIDTH` equals `A` and `Y` widths; `B_WIDTH` equals `B`
  width; `DIRECTION` 0/1 means left/right; `ARITHMETIC` 0/1 controls right
  sign fill. `A` is already truncated or extended to `WIDTH`. Signed shift
  amounts are rejected.
- `$reduce_and`, `$reduce_or`, `$reduce_bool`, and `$reduce_xor`: `A_WIDTH` equals
  the width of `A` and `Y_WIDTH` is one. Wider raw results are zero-filled by RTLIL
  connections. A multi-bit operand maps to a gate with one input bus in reduction
  mode. A one-bit operand uses the corresponding two-input gate and its identity
  constant.
- `SILICON_MUX`: `WIDTH` is the data width, `S_WIDTH` is the selector width,
  and `INPUTS` counts distinct data lanes. `A` packs those lanes in
  least-significant-lane-first order; `S` and `Y` have `S_WIDTH` and `WIDTH`
  bits. `TABLE` contains one unsigned `S_WIDTH`-bit lane index per binary
  selector value, packed least-significant-word first. Every index must be
  below `INPUTS`, and every data lane must appear. Export expands this cell
  to a standard `$bmux`.
- Dynamic bit and part selections (`$shiftx`) lower to word-wide mux stages.
  Signed negative offsets shift left; out-of-range selected bits remain unknown.
  Oversized offsets are checked without building a mux for every possible index.

`SILICON_MEMORY` represents one complete memory, using the `$mem_v2` packed-port
model. Parameters are `WIDTH`, `SIZE`, `ABITS`, `INIT`, `ID`, `RD_PORTS`, and
`WR_PORTS`; both port counts are always explicit. `RD_PORTS` counts independent
asynchronous reads. `WR_PORTS=0` describes ROM, and `WR_PORTS=1` describes RAM
with one positive-edge write port and per-bit write enables. Multiple write ports,
synchronous RAM read ports, read resets, and collision/priority modes remain
unsupported and are diagnosed before import.

| Port | Width | Meaning |
| --- | --- | --- |
| `RD_ADDR` | `ABITS * RD_PORTS` | Packed read addresses |
| `RD_DATA` | `WIDTH * RD_PORTS` | Packed read data |
| `WR_ADDR` | `ABITS * WR_PORTS` | Packed write addresses |
| `WR_DATA` | `WIDTH * WR_PORTS` | Packed write data |
| `WR_EN` | `WIDTH * WR_PORTS` | Per-bit write enables |
| `WR_CLK` | `WR_PORTS` | Positive-edge write clocks |

All buses pack ports least-significant-lane first, matching `$mem_v2`. ROM write
connections are empty arrays. A multi-read ROM imports as one `Memory` component
and one initialization image/document, with all read ports preserved. Clocked ROM
reads lower to external enabled address registers (or data registers for `SIZE=1`),
including falling-edge clocks. Enabled output holds use separate scalar latches;
these controls belong to the external storage rather than the memory cell.

Initialization can be fully binary, entirely X, or a byte-aligned binary prefix
followed by an UNKNOWN tail. Other mixed-X patterns and Z bits are rejected
explicitly; they are never converted to zero. Memory attributes, including
`silicon_mem_slug`, survive lowering. The cell preserves exact `SIZE` and `ABITS`,
including non-power-of-two depths and address buses wider than the minimum.

The native `Memory` component has a `type` property (`ROM` by default, or `RAM`).
Both modes provide independent asynchronous read ports controlled by `readPorts`.
RAM mode adds one positive-edge write port with independent address, data, and
per-bit write enable; ROM mode has no write or control inputs. Imported ROM read
selects use separate latches when output-hold behavior is required. Both modes
share `addressWidth` and `dataWidth`. A zero `depthOverride`
(the default) derives `2^addressWidth` words. A positive override selects an exact
depth within that address space. Imports configure both `SIZE` and `ABITS`
explicitly; wider address buses and out-of-range addresses survive save/load,
hydration, elaboration and export.
Effective depth and total capacity are read-only values
in the property panel, rather than additional serialized properties. The optional
`depthOverride` is under Advanced properties while automatic depth is active;
an active override remains visible. `binaryContents` and `padding` appear only for
binary-document initialization.

Geometry is independent of initialization. ROM always uses `Binary document`
initialization and hides the `initialization` selector. RAM exposes the selector
with `Uninitialized` (all UNKNOWN), `Zero`, or `Binary document`. `padding` selects
`Zero` or `Unknown` for any tail beyond the document's bits, including partial
words. The packed format maps byte bit `b` of byte `n` to memory bit `8*n+b`,
then to word `bit/dataWidth`, bit `bit%dataWidth`; words are not individually
byte-aligned. If the logical capacity ends within the final byte, its unused
high bits must be zero. Images exceeding the configured geometry are never
truncated. A document that becomes invalid after an external edit remains
selected and unresolved, with an error in the property panel; execution and
export fail until it is fixed. Removing or editing a document never resizes buses.
An entirely UNKNOWN imported ROM uses an empty binary document with `Unknown`
padding to preserve its initialization.

Selecting an initialization document automatically increases `addressWidth` when
needed. A smaller selection preserves the configured capacity. If an explicit
depth override is active, a larger selection extends it to the required word count
and grows the address bus only if needed. Canonical zero byte padding does not
require growth. Manual geometry edits that would truncate the selected image are
rejected atomically. External document edits never resize geometry: an oversized
image produces a geometry mismatch until geometry or contents are corrected.
Yosys import installs exact `SIZE` and `ABITS` without applying selection resizing.
Selection and any resulting geometry change form one undoable edit. Undo and redo
restore the recorded properties and connections, then resolve the current project
document; history never restores old binary bytes or silently resizes an interface
to accommodate subsequent document edits.

Geometry is validated before allocation: at most 1,048,576 words, 67,108,864
logical bits, and 1,048,576 aggregate port bits are supported. Default derived
depths that exceed these bounds are rejected. Wide address buses can still be
used with a small explicit depth. Immutable packed initialization images are
separate from the mutable RAM words owned by each elaborated runtime instance;
simulation writes never modify project documents or subsequent sessions.

RAM captures storage immediately on a possible positive clock edge, like registers
and flip-flops. Its asynchronous read outputs use the same staged wire transitions:
consumers sampling on that edge see the old read data, and the new data appears
when the output batch commits at the same simulation time. Read addresses are
recomputed on every evaluation, including while the clock stays high. Only changed
output wires schedule another forward-cone pass; writing an unread word needs no
extra evaluation. Generated clocks require successive staged output batches, each
with fresh edge history, rather than an immediate-output second pass.

RAM also claims its first write sample per output batch so repeated SCC evaluation
cannot overwrite it, and journals modified words for rollback if that batch is
cancelled or fails. The rollback action never schedules work or drives wires.
These are stronger guarantees than existing registers and flip-flops provide:
those components can recapture during repeated SCC evaluation, and cancellation
discards their staged outputs without restoring their internal state. Those
pre-existing limitations remain outside the RAM change. Cancellation after an
output batch commits does not undo that batch or earlier combinational changes.

`silicon_validate` rejects any cell outside this subset, including native
memories and unsupported operators. The memory pass diagnoses unsupported ROM
and RAM configurations before validation.

## Graphical bus connections

`silicon_gates` folds compatible scalar AND/OR chains into one reduction cell with
a packed input bus. Only selected gates whose output has one consumer are absorbed.
Shared outputs, `keep` attributes, and feedback loops prevent contraction.
Word-wide bitwise chains retain their two-input gates.

`silicon_mux` combines mux trees when every branch is a private mux with the same
child selector and data width. Combined selectors put the root bits first, which
preserves UNKNOWN/ERROR precedence. Combined selectors are limited to eight bits.
Priority chains, independent branch selectors and tapped intermediate outputs
keep their original structure. Both structure passes respect selection and
`keep` attributes and can be run repeatedly without further changes.

The mux pass also makes repeated lanes share a single data input. The optional
`selectionTable` property lists data-port indices in binary selector order, for example `0,1,0,2`
for a two-bit selector with three distinct choices. Empty uses the ordinary
one-input-per-selection layout. Table indices must cover every selector value
and use contiguous data-port indices starting at zero. Clear the table before
changing the selector width. Native save/load preserves the compact layout;
Yosys export expands it to a standard `$bmux`. Port tooltips list selector values.

Import keeps contiguous source slices as buses. One shared `WireSplitter` per
source exposes only the requested slices, including overlapping slices; an
ordinary part-select does not need a `WireMerger`. Concatenations use one merger
input per contiguous source or literal run. Repeated sign bits and high zero
padding of a contiguous source slice become `Extender` components.

`WireSplitter` retains its total input `size`. Its optional `slices` property is
a comma-separated list of `offset:width` pairs in output-port order, for example
`0:8,8:8,0:16` for two bytes and an overlapping half-word. An empty value retains
the original individual-bit outputs. `WireMerger` has an optional `widths`
property listing input widths in least-significant-first order, for example
`8,8,16` for a 32-bit output. The widths must sum to `size`; an empty value
retains individual-bit inputs. Both configurations survive native save/load and
Verilog export. The editor labels bus ports with their bit ranges.
