#include "src/wb/effect_handle.hpp"
#include <cassert>
#include <type_traits>

int main() {
  static_assert(!std::is_copy_constructible_v<wb::EffectHandle>);
  static_assert(!std::is_copy_assignable_v<wb::EffectHandle>);
  auto h = wb::EffectHandle::create({1, 2});
  h = wb::EffectHandle::consume(std::move(h), 3);
  assert(h.valid());
  assert(h.next_index() == 3);
  assert((h.table() == std::vector<std::uint64_t>{1, 2, 3}));
  h = wb::EffectHandle::suspend(std::move(h));
  assert(h.next_index() == 3);
  h = wb::EffectHandle::rollback(std::move(h), 2);
  assert((h.table() == std::vector<std::uint64_t>{1, 2}));
  auto branches = wb::EffectHandle::fork(std::move(h));
  assert(!h.valid());
  assert(branches.first.next_index() == 2 && branches.second.next_index() == 2);
  branches.first = wb::EffectHandle::consume(std::move(branches.first), 9);
  assert(branches.first.next_index() == 3);
  assert(branches.second.next_index() == 2);
  assert((branches.second.table() == std::vector<std::uint64_t>{1, 2}));
  auto restored = wb::EffectHandle::restore(std::move(branches.second));
  assert((restored.table() == std::vector<std::uint64_t>{1, 2}));
  return 0;
}
