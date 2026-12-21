# Preserve the upstream container; repair its throwing-constructor contract.
include("${CMAKE_CURRENT_LIST_DIR}/cmake/derive.cmake")

file(READ "${SLOT_VECTOR_INPUT}" slot_source)
set(old_insert "[[nodiscard]] SlotId insert(Args&&... args) noexcept {\n        const u32 index = FreeValueIndex();\n        new (&values[index].object) T(std::forward<Args>(args)...);")
eden_patch(slot_source "${old_insert}"
    [=[[[nodiscard]] SlotId insert(Args&&... args) {
        const u32 index = FreeValueIndex();
        try {
            new (&values[index].object) T(std::forward<Args>(args)...);
        } catch (...) {
            free_list.push_back(index); // Restores the popped slot without allocating.
            throw;
        }]=])
write_derived("${SLOT_VECTOR_OUTPUT}" "${slot_source}")
