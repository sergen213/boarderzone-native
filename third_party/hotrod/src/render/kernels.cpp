#include "render/kernels.h"

#include <algorithm>
#include <vector>

namespace hr::render {
namespace {

std::vector<std::span<const KernelSource>>& addedTables()
{
    static std::vector<std::span<const KernelSource>> tables;
    return tables;
}

} // namespace

void addKernels(std::span<const KernelSource> table)
{
    addedTables().push_back(table);
}

const KernelSource* findKernel(std::string_view name)
{
    const auto in = [name](std::span<const KernelSource> table) -> const KernelSource* {
        const auto found = std::ranges::find(table, name, &KernelSource::name);
        return found == table.end() ? nullptr : &*found;
    };
    if (const auto* kernel = in(builtinKernels()))
        return kernel;
    for (const auto table : addedTables())
        if (const auto* kernel = in(table))
            return kernel;
    return nullptr;
}

} // namespace hr::render
