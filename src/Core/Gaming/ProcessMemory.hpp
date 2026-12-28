#pragma once

namespace Acheron {
namespace Core {
namespace ProcessMemory {

// after a lot was freed: allocators hold on to it otherwise
void giveBackUnused();

} // namespace ProcessMemory
} // namespace Core
} // namespace Acheron
