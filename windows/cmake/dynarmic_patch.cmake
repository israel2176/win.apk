# Run in the fetched dynarmic's source folder (FetchContent's PATCH_COMMAND):
# three changes to it, made by string replacement so that they apply whatever
# the checkout's line endings, and again on a tree that already has them.
#
# 1. Win.apk runs dynarmic with Unsafe_InaccurateNaN (arm64_jit.cpp), which is
# meant to change only which NaN a result is. For FRECPS and FRSQRTS (scalar
# and vector) it also dropped their special case: 0 times infinity is 2.0
# (1.5), not NaN, which keeps a NEON reciprocal or 1/sqrt estimate of 0 at
# infinity. Those four fast paths are turned off; dynarmic's exact path (an
# FMA and a check) runs instead.
set(fast "&& ctx.HasOptimization(OptimizationFlag::Unsafe_InaccurateNaN)) {")
set(fp "src/dynarmic/backend/x64/emit_x64_floating_point.cpp")
set(vfp "src/dynarmic/backend/x64/emit_x64_vector_floating_point.cpp")
set(off "&& false /* Win.apk: the step has special cases (0 * inf) besides NaNs */) {")
foreach(spec
    "${fp}@if (code.HasHostFeature(HostFeature::FMA) "
    "${fp}@if (code.HasHostFeature(HostFeature::FMA | HostFeature::AVX) "
    "${vfp}@if (code.HasHostFeature(HostFeature::FMA | HostFeature::AVX) ")
  string(REPLACE "@" ";" parts "${spec}")
  list(GET parts 0 file)
  list(GET parts 1 head)
  file(READ "${file}" text)
  string(REPLACE "${head}${fast}" "${head}${off}" text "${text}")
  file(WRITE "${file}" "${text}")
endforeach()
# Two in each file: the scalar and vector RecipStepFused and RSqrtStepFused.
foreach(file "${fp}" "${vfp}")
  file(READ "${file}" text)
  string(REGEX MATCHALL "Win\\.apk: the step has special cases" found "${text}")
  list(LENGTH found n)
  if(NOT n EQUAL 2)
    message(FATAL_ERROR "dynarmic_patch.cmake: ${file} changed upstream (${n} of 2 places found)")
  endif()
endforeach()

# 2. A fault in a guest load or store goes to the app's signal handler with the
# registers as they are there (arm64_jit.cpp, check_halt_on_memory_access), for
# which dynarmic leaves out its whole get/set elimination: every register read
# and write of a block then goes to memory. Only one half of the pass is in the
# way, dropping a register's write because the block writes it again later. It
# runs, and keeps the writes made before a load or store.
set(iface "src/dynarmic/backend/x64/a64_interface.cpp")
file(READ "${iface}" text)
string(REPLACE "OptimizationFlag::GetSetElimination) && !conf.check_halt_on_memory_access)"
               "OptimizationFlag::GetSetElimination) /* Win.apk: keeps the writes before a load or store */)"
               text "${text}")
file(WRITE "${iface}" "${text}")
if(NOT text MATCHES "Win\\.apk: keeps the writes")
  message(FATAL_ERROR "dynarmic_patch.cmake: ${iface} changed upstream")
endif()
set(pass "src/dynarmic/ir/opt/a64_get_set_elimination_pass.cpp")
file(READ "${pass}" text)
if(NOT text MATCHES "Win\\.apk: what was written")
  string(REPLACE "        default: {"
"        default: {
            if (inst->IsMemoryReadOrWrite()) {  // Win.apk: what was written before it stays written
                for (auto& info : reg_info) info.set_instruction_present = false;
                for (auto& info : vec_info) info.set_instruction_present = false;
                sp_info.set_instruction_present = false;
                nzcv_info.set_instruction_present = false;
            }"
                 text "${text}")
  file(WRITE "${pass}" "${text}")
endif()
if(NOT text MATCHES "Win\\.apk: what was written")
  message(FATAL_ERROR "dynarmic_patch.cmake: ${pass} changed upstream")
endif()

# 3. A load whose result nothing uses still faults: it is how a managed
# runtime's code checks a pointer for null (ldr wzr, [x0]). dynarmic takes it
# for dead code.
set(inst "src/dynarmic/ir/microinstruction.cpp")
file(READ "${inst}" text)
if(NOT text MATCHES "Win\\.apk: a load may fault")
  string(REGEX REPLACE "(bool Inst::MayHaveSideEffects\\(\\) const {[^}]*return )"
                       "\\1IsMemoryRead()  /* Win.apk: a load may fault */\n        || " text "${text}")
  file(WRITE "${inst}" "${text}")
endif()
if(NOT text MATCHES "Win\\.apk: a load may fault")
  message(FATAL_ERROR "dynarmic_patch.cmake: ${inst} changed upstream")
endif()
