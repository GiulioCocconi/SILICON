/* SILICON's word-level RTLIL legalization and capability boundary. */
#include "kernel/rtlil.h"
#include "kernel/yosys.h"

#include <algorithm>
#include <limits>
#include <string>
#include <vector>

USING_YOSYS_NAMESPACE
PRIVATE_NAMESPACE_BEGIN

namespace {
RTLIL::IdString id(const char* name) { return RTLIL::escape_id(name); }

int width(RTLIL::Module* module, RTLIL::Cell* cell, RTLIL::IdString key)
{
  if (!cell->hasParam(key))
    log_error("SILICON: missing %s in module %s cell %s (%s).\n", log_id(key),
              log_id(module), log_id(cell), log_id(cell->type));
  int result = cell->getParam(key).as_int();
  if (result <= 0 || result > std::numeric_limits<unsigned short>::max())
    log_error("SILICON: invalid %s in module %s cell %s (%s): %d.\n", log_id(key),
              log_id(module), log_id(cell), log_id(cell->type), result);
  return result;
}

bool flag(RTLIL::Module* module, RTLIL::Cell* cell, RTLIL::IdString key)
{
  if (!cell->hasParam(key))
    log_error("SILICON: missing %s in module %s cell %s (%s).\n", log_id(key),
              log_id(module), log_id(cell), log_id(cell->type));
  auto value = cell->getParam(key);
  if (!value.is_fully_def() || (value.as_int() != 0 && value.as_int() != 1))
    log_error("SILICON: invalid %s in module %s cell %s (%s).\n", log_id(key),
              log_id(module), log_id(cell), log_id(cell->type));
  return value.as_int() == 1;
}

RTLIL::SigSpec port(RTLIL::Module* module, RTLIL::Cell* cell, RTLIL::IdString key,
                    int expected)
{
  auto value = cell->getPort(key);
  if (GetSize(value) != expected)
    log_error("SILICON: invalid %s width in module %s cell %s (%s): expected %d, got %d.\n",
              log_id(key), log_id(module), log_id(cell), log_id(cell->type), expected,
              GetSize(value));
  return value;
}

void narrowTruth(RTLIL::Module* module, RTLIL::Cell* cell, int yWidth)
{
  auto y = port(module, cell, ID::Y, yWidth);
  if (yWidth > 1) {
    module->connect(y.extract(1, yWidth - 1), RTLIL::SigSpec(RTLIL::State::S0, yWidth - 1));
    cell->setPort(ID::Y, y.extract(0, 1));
  }
}

void normalizeOperand(RTLIL::Module* module, RTLIL::Cell* cell, RTLIL::IdString key,
                      int originalWidth, int targetWidth, bool signExtend)
{
  auto signal = port(module, cell, key, originalWidth);
  signal.extend_u0(targetWidth, signExtend);
  cell->setPort(key, signal);
}

void runLogic(RTLIL::Design* design)
{
  for (auto* module : design->selected_modules())
    for (auto* cell : module->selected_cells()) {
      if (cell->type.in(ID($reduce_and), ID($reduce_or), ID($reduce_xor),
                        ID($reduce_bool))) {
        narrowTruth(module, cell, width(module, cell, ID::Y_WIDTH));
        cell->setParam(ID::Y_WIDTH, 1);
        continue;
      }
      int mode = cell->type == ID($logic_and) ? 0 : cell->type == ID($logic_or) ? 1
                 : cell->type == ID($logic_not) ? 2 : -1;
      if (mode < 0) continue;
      int aWidth = width(module, cell, ID::A_WIDTH);
      int yWidth = width(module, cell, ID::Y_WIDTH);
      (void)flag(module, cell, ID::A_SIGNED);
      port(module, cell, ID::A, aWidth);
      if (mode != 2) {
        int bWidth = width(module, cell, ID::B_WIDTH);
        (void)flag(module, cell, ID::B_SIGNED);
        port(module, cell, ID::B, bWidth);
        cell->setParam(ID::B_WIDTH, bWidth);
      }
      narrowTruth(module, cell, yWidth);
      cell->parameters.clear();
      cell->setParam(id("MODE"), mode);
      cell->setParam(ID::A_WIDTH, aWidth);
      if (mode != 2) cell->setParam(ID::B_WIDTH, GetSize(cell->getPort(ID::B)));
      cell->type = id("SILICON_LOGIC");
    }
}

void runCompare(RTLIL::Design* design)
{
  for (auto* module : design->selected_modules())
    for (auto* cell : module->selected_cells()) {
      bool invert = cell->type == ID($ne);
      int mode = (cell->type == ID($eq) || invert) ? 0 : cell->type == ID($lt) ? 1
                 : cell->type == ID($le) ? 2 : cell->type == ID($gt) ? 3
                 : cell->type == ID($ge) ? 4 : -1;
      if (mode < 0) continue;
      int aWidth = width(module, cell, ID::A_WIDTH);
      int bWidth = width(module, cell, ID::B_WIDTH);
      int yWidth = width(module, cell, ID::Y_WIDTH);
      bool aSigned = flag(module, cell, ID::A_SIGNED);
      bool bSigned = flag(module, cell, ID::B_SIGNED);
      bool sign = aSigned && bSigned;
      int targetWidth = std::max(aWidth, bWidth);
      normalizeOperand(module, cell, ID::A, aWidth, targetWidth, sign);
      normalizeOperand(module, cell, ID::B, bWidth, targetWidth, sign);
      narrowTruth(module, cell, yWidth);
      if (invert) {
        RTLIL::SigSpec equal(module->addWire(NEW_ID));
        module->addNot(NEW_ID, equal, cell->getPort(ID::Y));
        cell->setPort(ID::Y, equal);
      }
      cell->parameters.clear();
      cell->setParam(ID::WIDTH, targetWidth);
      cell->setParam(id("MODE"), mode);
      cell->setParam(id("SIGNED"), sign ? 1 : 0);
      cell->type = id("SILICON_COMPARE");
    }
}

// Unlike logical shifts, dynamic selections fill out-of-range bits with X.
// Keep the muxes word-wide and collapse all excessive shift bits into one test.
RTLIL::SigSpec selectionShift(RTLIL::Module* module, RTLIL::SigSpec value,
                              const RTLIL::SigSpec& amount, bool left,
                              RTLIL::Cell*& finalMux)
{
  const int dataWidth = GetSize(value);
  int       bit       = 0;
  for (int distance = 1; bit < GetSize(amount) && distance < dataWidth;
       ++bit, distance *= 2) {
    RTLIL::SigSpec shifted;
    if (left) {
      shifted = RTLIL::SigSpec(RTLIL::State::Sx, distance);
      shifted.append(value.extract(0, dataWidth - distance));
    } else {
      shifted = value.extract(distance, dataWidth - distance);
      shifted.append(RTLIL::SigSpec(RTLIL::State::Sx, distance));
    }
    RTLIL::SigSpec next(module->addWire(NEW_ID, dataWidth));
    finalMux = module->addMux(NEW_ID, value, shifted, amount[bit], next);
    value = next;
  }
  if (bit < GetSize(amount)) {
    RTLIL::SigSpec overflow(module->addWire(NEW_ID));
    module->addReduceOr(NEW_ID, amount.extract(bit, GetSize(amount) - bit), overflow);
    RTLIL::SigSpec next(module->addWire(NEW_ID, dataWidth));
    finalMux = module->addMux(NEW_ID, value, RTLIL::SigSpec(RTLIL::State::Sx, dataWidth),
                              overflow, next);
    value = next;
  }
  return value;
}

void lowerSelection(RTLIL::Module* module, RTLIL::Cell* cell)
{
  const int aWidth = width(module, cell, ID::A_WIDTH);
  const int bWidth = width(module, cell, ID::B_WIDTH);
  const int yWidth = width(module, cell, ID::Y_WIDTH);
  (void)flag(module, cell, ID::A_SIGNED);
  const bool signedOffset = flag(module, cell, ID::B_SIGNED);
  auto       a            = port(module, cell, ID::A, aWidth);
  const auto b            = port(module, cell, ID::B, bWidth);
  const auto y            = port(module, cell, ID::Y, yWidth);
  // Pad before shifting so negative offsets can move input bits into a wider Y.
  if (yWidth > aWidth)
    a.append(RTLIL::SigSpec(RTLIL::State::Sx, yWidth - aWidth));
  RTLIL::Cell* finalMux = nullptr;
  auto         result   = selectionShift(module, a, b, false, finalMux);
  if (signedOffset) {
    RTLIL::SigSpec magnitude(module->addWire(NEW_ID, bWidth));
    module->addNeg(NEW_ID, b, magnitude);
    const auto     negative = selectionShift(module, a, magnitude, true, finalMux);
    RTLIL::SigSpec selected(module->addWire(NEW_ID, GetSize(a)));
    finalMux = module->addMux(NEW_ID, result, negative, b[bWidth - 1], selected);
    result = selected;
  }
  // Retain the final computation and its dependency cone, without protecting
  // every intermediate or spreading unrelated source attributes.
  if (cell->get_bool_attribute(ID::keep)) {
    log_assert(finalMux != nullptr);
    finalMux->attributes[ID::keep] = cell->attributes.at(ID::keep);
  }
  module->connect(y, result.extract(0, yWidth));
  module->remove(cell);
}

void runShift(RTLIL::Design* design)
{
  for (auto* module : design->selected_modules()) {
    // Selection lowering adds cells, so iterate a snapshot of the selection.
    const auto                      selected = module->selected_cells();
    const std::vector<RTLIL::Cell*> cells(selected.begin(), selected.end());
    for (auto* cell : cells) {
      if (cell->type == ID($shiftx)) {
        lowerSelection(module, cell);
        continue;
      }
      int direction = cell->type == ID($shl) ? 0 :
                      (cell->type == ID($shr) || cell->type == ID($sshr)) ? 1 : -1;
      if (direction < 0) continue;
      bool arithmeticCell = cell->type == ID($sshr);
      int aWidth = width(module, cell, ID::A_WIDTH);
      int bWidth = width(module, cell, ID::B_WIDTH);
      int yWidth = width(module, cell, ID::Y_WIDTH);
      bool signedInput = flag(module, cell, ID::A_SIGNED);
      if (flag(module, cell, ID::B_SIGNED))
        log_error("SILICON: unsupported signed shift amount in module %s cell %s (%s).\n",
                  log_id(module), log_id(cell), log_id(cell->type));
      normalizeOperand(module, cell, ID::A, aWidth, yWidth, signedInput);
      port(module, cell, ID::B, bWidth);
      port(module, cell, ID::Y, yWidth);
      cell->parameters.clear();
      cell->setParam(ID::WIDTH, yWidth);
      cell->setParam(id("B_WIDTH"), bWidth);
      cell->setParam(id("DIRECTION"), direction);
      cell->setParam(id("ARITHMETIC"), arithmeticCell && signedInput ? 1 : 0);
      cell->type = id("SILICON_SHIFT");
    }
  }
}

bool supported(RTLIL::IdString type)
{
  // clang-format off
  static const pool<RTLIL::IdString> types = {
    ID($and), ID($or), ID($xor), ID($not), ID($tribuf), ID($_NAND_), ID($_NOR_),
    ID($reduce_and), ID($reduce_or), ID($reduce_xor), ID($reduce_bool),
    ID($pos), ID($add), ID($sub), ID($neg), ID($mux), ID($bmux), ID($demux),
    ID($adffe),
    id("SILICON_MEMORY"), id("SILICON_LOGIC"), id("SILICON_COMPARE"),
    id("SILICON_SHIFT"), id("SILICON_DFF"), id("SILICON_DFFE"),
    id("SILICON_MUX"),
    id("SILICON_DLATCH"), id("SILICON_DFFSR"), id("SILICON_DFFSRE"),
    id("SILICON_JKFF"), id("SILICON_HALF_ADDER"), id("SILICON_FULL_ADDER"),
    id("SILICON_ADDER"), id("SILICON_MULTIPLIER"), id("SILICON_DIVIDER"),
    id("SILICON_PIPO"), id("SILICON_PISO"),
    id("SILICON_SIPO"), id("SILICON_SISO")};
  // clang-format on
  return types.count(type);
}

void runValidate(RTLIL::Design* design)
{
  for (auto* module : design->selected_modules())
    for (auto* cell : module->selected_cells()) {
      if (supported(cell->type) || design->module(cell->type)) continue;
      log_error("SILICON: unsupported cell type %s in module %s cell %s.\n",
                log_id(cell->type), log_id(module), log_id(cell));
    }
}
}

struct SiliconLogicPass : Pass {
  SiliconLogicPass() : Pass("silicon_logic", "legalize word-level logical operators") {}
  void execute(std::vector<std::string> args, RTLIL::Design* design) override {
    extra_args(args, 1, design); runLogic(design);
  }
} SiliconLogicPass;

struct SiliconComparePass : Pass {
  SiliconComparePass() : Pass("silicon_compare", "normalize comparison widths and signedness") {}
  void execute(std::vector<std::string> args, RTLIL::Design* design) override {
    extra_args(args, 1, design); runCompare(design);
  }
} SiliconComparePass;

struct SiliconShiftPass : Pass {
  SiliconShiftPass() : Pass("silicon_shift", "normalize shift widths and modes") {}
  void execute(std::vector<std::string> args, RTLIL::Design* design) override {
    extra_args(args, 1, design); runShift(design);
  }
} SiliconShiftPass;

struct SiliconValidatePass : Pass {
  SiliconValidatePass() : Pass("silicon_validate", "reject cells outside SILICON's canonical subset") {}
  void execute(std::vector<std::string> args, RTLIL::Design* design) override {
    extra_args(args, 1, design); runValidate(design);
  }
} SiliconValidatePass;

struct SiliconLegalizePass : Pass {
  SiliconLegalizePass() : Pass("silicon_legalize", "run SILICON's ordered legalization pipeline") {}
  void execute(std::vector<std::string> args, RTLIL::Design* design) override {
    if (args.size() != 2)
      log_error("Usage: silicon_legalize <technology-map-path>\n");
    // Infer separate tri-state drivers before mux optimizations require unique drivers.
    Pass::call(design, "tribuf");
    Pass::call(design, "silicon_pmux_bmux");
    Pass::call(design, "silicon_eq_decoder");
    Pass::call(design, "pmuxtree");
    Pass::call(design, "delete t:$scopeinfo");
    Pass::call(design, "opt -nosdff");
    // Recombine per-bit write ports emitted by write_verilog when they share
    // an address and clock, preserving independently addressed write ports.
    Pass::call(design, "memory_share -nosat -nowiden");
    // ROM imports encode clocked reads. RAM imports use asynchronous reads,
    // so only apply memory_dff to read-only memories.
    Pass::call(design, "memory_dff t:$mem_v2 r:WR_PORTS=0 %i");
    Pass::call(design, "silicon_memrd_address");
    Pass::call(design, "silicon_memory_lower");
    Pass::call(design, "silicon_logic");
    Pass::call(design, "silicon_compare");
    Pass::call(design, "silicon_shift");
    Pass::call(design, "simplemap t:$and r:Y_WIDTH=1 %i t:$or r:Y_WIDTH=1 %i "
                       "t:$xor r:Y_WIDTH=1 %i t:$not r:Y_WIDTH=1 %i");
    Pass::call(design, "extract_fa");
    // The vector overload preserves a parsed path as one argument, including spaces.
    Pass::call(design, std::vector<std::string>{"techmap", "-map", args[1]});
    Pass::call(design, "opt_clean");
    Pass::call(design, "silicon_gates");
    Pass::call(design, "silicon_mux");
    Pass::call(design, "silicon_validate");
  }
} SiliconLegalizePass;

PRIVATE_NAMESPACE_END
