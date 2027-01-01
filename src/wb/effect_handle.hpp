// effect_handle.hpp — move-only linear effect handle for EFF-1..6.
// Every operation consumes the handle by rvalue reference; copying is
// deleted, and using an lvalue (a second use of a variable) is a compile
// error. The Lean counterpart is formal/EffectHandle.lean.
#ifndef WB_EFFECT_HANDLE_HPP
#define WB_EFFECT_HANDLE_HPP
#include <cstddef>
#include <cstdint>
#include <stdexcept>
#include <utility>
#include <vector>

namespace wb {

class EffectHandle {
 public:
  EffectHandle() = delete;
  explicit EffectHandle(std::vector<std::uint64_t> table)
      : tbl_(std::move(table)), live_(true) {}
  EffectHandle(const EffectHandle&) = delete;
  EffectHandle& operator=(const EffectHandle&) = delete;
  EffectHandle(EffectHandle&& other) noexcept
      : tbl_(std::move(other.tbl_)), live_(other.live_) {
    other.live_ = false;
    other.tbl_.clear();
  }
  EffectHandle& operator=(EffectHandle&& other) noexcept {
    if (this != &other) {
      tbl_ = std::move(other.tbl_);
      live_ = other.live_;
      other.live_ = false;
      other.tbl_.clear();
    }
    return *this;
  }
  ~EffectHandle() = default;

  static EffectHandle create(std::vector<std::uint64_t> table) {
    return EffectHandle(std::move(table));
  }

  // EFF-1/5: append one fresh answer; consumes the handle.
  [[nodiscard]] static EffectHandle consume(EffectHandle&& h, std::uint64_t answer) {
    h.require();
    std::vector<std::uint64_t> t = std::move(h.tbl_);
    h.live_ = false;
    t.push_back(answer);
    return EffectHandle(std::move(t));
  }

  // EFF-2: suspension is an effect-boundary identity; consumes and returns one handle.
  [[nodiscard]] static EffectHandle suspend(EffectHandle&& h) {
    h.require();
    std::vector<std::uint64_t> t = std::move(h.tbl_);
    h.live_ = false;
    return EffectHandle(std::move(t));
  }

  // EFF-4: split one snapshot into two independent branch handles.
  [[nodiscard]] static std::pair<EffectHandle, EffectHandle> fork(EffectHandle&& h) {
    h.require();
    std::vector<std::uint64_t> left = h.tbl_;
    std::vector<std::uint64_t> right = h.tbl_;
    h.tbl_.clear();
    h.live_ = false;
    return {EffectHandle(std::move(left)), EffectHandle(std::move(right))};
  }

  // EFF-3: rollback truncates to the snapshot prefix; consumes the old handle.
  [[nodiscard]] static EffectHandle rollback(EffectHandle&& h, std::size_t prefix_len) {
    h.require();
    std::vector<std::uint64_t> t = std::move(h.tbl_);
    h.live_ = false;
    if (prefix_len < t.size()) t.resize(prefix_len);
    return EffectHandle(std::move(t));
  }

  // EFF-6: capture/restore are value moves of the whole handle.
  [[nodiscard]] static EffectHandle restore(EffectHandle&& h) { return suspend(std::move(h)); }

  std::size_t next_index() const { require(); return tbl_.size(); }
  const std::vector<std::uint64_t>& table() const { require(); return tbl_; }
  bool valid() const noexcept { return live_; }

 private:
  void require() const {
    if (!live_) throw std::logic_error("EffectHandle used after move");
  }
  std::vector<std::uint64_t> tbl_;
  bool live_ = false;
};

}  // namespace wb
#endif
