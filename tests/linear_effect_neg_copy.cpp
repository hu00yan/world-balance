#include "src/wb/effect_handle.hpp"
int main() {
  auto a = wb::EffectHandle::create({1});
  auto b = a;  // must not compile: linear handle is not copyable
  return (int)b.next_index();
}
