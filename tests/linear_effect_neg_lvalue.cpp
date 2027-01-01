#include "src/wb/effect_handle.hpp"
int main() {
  auto a = wb::EffectHandle::create({1});
  auto b = wb::EffectHandle::suspend(a);  // must not compile: use requires std::move
  return (int)b.next_index();
}
