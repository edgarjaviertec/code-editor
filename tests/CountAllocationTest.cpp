// Fallo de memoria al preparar un conteo. Va en su propio ejecutable porque sustituye operator new, y eso
// afectaría a todas las demás pruebas si compartieran binario.
#include "editor/EditorEngine.hpp"

#include <gtest/gtest.h>

#include <atomic>
#include <cstdlib>
#include <new>
#include <string>

using editor::DocumentId;
using editor::EditorEngine;

// Permite simular un fallo de memoria: con el indicador activo, las reservas grandes lanzan bad_alloc.
// Las demás, y todas con el indicador apagado, pasan a malloc como siempre.
namespace {
std::atomic_bool failBigAllocations{false};
constexpr std::size_t kBigAllocation = 256 * 1024;
}

void *operator new(std::size_t size)
{
    if (size >= kBigAllocation && failBigAllocations.load())
        throw std::bad_alloc();
    if (void *memory = std::malloc(size ? size : 1))
        return memory;
    throw std::bad_alloc();
}

void operator delete(void *memory) noexcept { std::free(memory); }
void operator delete(void *memory, std::size_t) noexcept { std::free(memory); }

TEST(CountAllocationTest, ClosingAfterAFailedFirstCopyIsSafeAndTheCountCanBeRetried)
{
    EditorEngine engine;
    const DocumentId id = engine.newDocument(std::string(512 * 1024, 'a'));
    failBigAllocations = true;
    EXPECT_THROW(engine.prepareCount(id, "a", {}, std::nullopt), std::bad_alloc);
    failBigAllocations = false;
    // Reintentar funciona y no deja una petición a medias.
    const auto request = engine.prepareCount(id, "a", {}, std::nullopt);
    EXPECT_EQ(EditorEngine::perform(request).count, 512u * 1024u);

    const DocumentId other = engine.newDocument(std::string(512 * 1024, 'a'));
    failBigAllocations = true;
    EXPECT_THROW(engine.prepareCount(other, "a", {}, std::nullopt), std::bad_alloc);
    failBigAllocations = false;
    EXPECT_TRUE(engine.close(other, true));
    EXPECT_TRUE(engine.close(id, true));
}
