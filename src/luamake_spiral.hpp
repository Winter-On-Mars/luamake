#ifndef __LUAMAKE_SPIRAL_HPP
#define __LUAMAKE_SPIRAL_HPP

#include "common.hpp"

#include <concepts>
#include <cstring>
#include <filesystem>
#include <format>
#include <span>
#include <string_view>
#include <variant>
#include <vector>

namespace luamake {
// forward decls because i'm lazy
namespace builtins {
struct Module;
}

namespace spl {
template <class T> struct Serializer {
  Serializer() = delete;
  Serializer(Serializer const &) = delete;
  Serializer &operator=(Serializer const &) = delete;
};

struct ByteBuffer {
  ByteBuffer() noexcept(false)
      : bytes(std::make_unique<u8[]>(1 << 16)), size(0), cap(0) {}
  ByteBuffer(std::unique_ptr<u8[]> &&bytes, u64 size) noexcept(false)
      : bytes(std::move(bytes)), size(0), cap(size) {}

  std::unique_ptr<u8[]> bytes = nullptr;
  u64 size = 0;
  u64 cap = 0;

  auto resize(u64 at_least = 0) -> void {
    auto const new_cap = 3 * cap / 2 + at_least;
    auto new_buffer = ::std::make_unique<u8[]>(new_cap);
    ::memcpy(new_buffer.get(), bytes.get(), size);
    bytes = std::move(new_buffer);
    cap = new_cap;
  }

  template <class T, std::endian end = std::endian::native>
    requires std::integral<std::remove_cvref_t<T>>
  [[nodiscard]]
  auto read() -> T;

  template <class T>
  [[nodiscard]] auto readv(size_t const) -> std::unique_ptr<T[]>;

  template <std::endian> auto write(std::integral auto) -> void;
  template <class T, std::endian> auto writev(std::span<T const> const) -> void;
  template <class T, std::endian> auto writev(std::span<T> const) -> void;

  auto check(size_t const n_bytes, std::string_view const type) -> void {
    [[unlikely]]
    if (size + n_bytes > cap) {
      throw std::runtime_error(std::format(
          "Attempting to read [{0:} ({0:x})] bytes for [{1:}], but not enough "
          "bytes available in buffer. Current position in buffer = [{2:}], "
          "size "
          "of buffer = [{3:}].",
          n_bytes, type, size, cap));
    }
  }
};

template <class T, std::endian end>
  requires std::integral<std::remove_cvref_t<T>>
[[nodiscard]]
auto ByteBuffer::read() -> T {
  check(sizeof(T), LM_STRINGIFY(T));
  auto res = T{};
  memcpy(&res, bytes.get() + size, sizeof(T));
  size += sizeof(std::remove_cvref_t<T>);
  return hto<end>(res);
}

template <class T>
[[nodiscard]]
auto ByteBuffer::readv(size_t const number) -> std::unique_ptr<T[]> {
  check(number * sizeof(T), "vectorized read");
  auto res = std::make_unique<T[]>(number);
  memcpy(res.get(), bytes.get() + size, number * sizeof(T));
  size += number * sizeof(T);
  return res;
}

template <std::endian end = std::endian::native>
auto ByteBuffer::write(std::integral auto t) -> void {
  [[unlikely]]
  if (size + sizeof(t) >= cap)
    resize(sizeof(t));
  auto const bswap = hto<end>(t);
  ::memcpy(bytes.get() + size, &bswap, sizeof(t));
  size += sizeof(t);
}

template <class T, std::endian end = std::endian::native>
auto ByteBuffer::writev(std::span<T const> const span) -> void {
  [[unlikely]]
  if (size + sizeof(decltype(span.size())) + span.size_bytes() >= cap)
    resize(sizeof(decltype(span.size())) + span.size_bytes());
  auto const bswap = hto<end>(span.size());
  ::memcpy(bytes.get() + size, &bswap, sizeof(decltype(span.size())));
  ::memcpy(bytes.get() + size + sizeof(decltype(span.size())), span.data(),
           span.size_bytes());
  size += sizeof(decltype(span.size())) + span.size_bytes();
}

// ?????
template <class T, std::endian end = std::endian::native>
auto ByteBuffer::writev(std::span<T> const span) -> void {
  [[unlikely]]
  if (size + sizeof(decltype(span.size())) + span.size_bytes() >= cap)
    resize(sizeof(decltype(span.size())) + span.size_bytes());
  auto const bswap = hto<end>(span.size());
  ::memcpy(bytes.get() + size, &bswap, sizeof(decltype(span.size())));
  ::memcpy(bytes.get() + size + sizeof(decltype(span.size())), span.data(),
           span.size_bytes());
  size += sizeof(decltype(span.size())) + span.size_bytes();
}

namespace detail {
[[maybe_unused]]
constexpr auto serialize_impl(ByteBuffer &bytes) noexcept -> void {}

template <class First, class... Args>
auto serialize_impl(ByteBuffer &bytes, First &&first,
                    Args &&...args) noexcept(false) -> void {
  using First_t = std::remove_cvref<First>::type;
  auto cereal = Serializer<First_t>(bytes);
  cereal.serialize(std::forward<First>(first));
  if constexpr (sizeof...(Args) == 0) {
    return;
  }
  serialize_impl(bytes, std::forward<Args>(args)...);
}
} // namespace detail

template <class T> struct Serializer<std::vector<T>> {
  Serializer(ByteBuffer &bytes) noexcept : bytes(bytes) {}
  auto serialize(std::span<T const> const) -> void;
  ByteBuffer &bytes;
};

template <class T>
  requires std::convertible_to<T, std::string_view>
struct Serializer<T> {
  Serializer(ByteBuffer &bytes) noexcept : bytes(bytes) {}
  auto serialize(std::string_view const) -> void;
  ByteBuffer &bytes;
};

template <class T>
  requires std::convertible_to<std::is_enum<T>, std::true_type>
struct Serializer<T> {
  Serializer(ByteBuffer &bytes) noexcept : bytes(bytes) {}
  auto serialize(T) -> void;
  ByteBuffer &bytes;
};

template <class T>
auto Serializer<std::vector<T>>::serialize(std::span<T const> const span)
    -> void {
  auto const span_size = span.size();
  bytes.write(span_size);
  auto str_serializer = Serializer<std::string_view>(bytes);
  for (auto i = size_t{}; i < span_size; ++i) {
    // this this causes an issue, but we'll test it
    str_serializer.serialize(std::string_view(span[i]));
  }
}

template <class T>
  requires std::convertible_to<T, std::string_view>
auto Serializer<T>::serialize(std::string_view const str) -> void {
  // NOTE: writev writes the number of elements of the span, not the number of
  // bytes (although on linux (and maybe mac?) sizeof(char) == sizeof(byte))
  // either way it means we don't have to write the strings size here
  bytes.writev(std::span{str.data(), str.size() * sizeof(char)});
}

template <class T>
// i hate this
  requires std::convertible_to<std::is_enum<T>, std::true_type>
auto Serializer<T>::serialize(T t) -> void {
  bytes.write(static_cast<std::underlying_type_t<T>>(t));
}

template <class... Args>
[[nodiscard]]
auto serialize(Args &&...args) noexcept(false) -> ByteBuffer {
  auto bytes = ByteBuffer();
  detail::serialize_impl(bytes, std::forward<Args>(args)...);
  return bytes;
}

/*
auto serialize(builtins::Module const &, std::span<std::string_view const> &&,
               std::filesystem::path const &) noexcept(false) -> void;
               */

auto deserialize(std::filesystem::path const &path) noexcept(false)
    -> std::variant<std::pair<builtins::Module, std::vector<std::string>>,
                    std::string>;

template <class T> struct Deserializer {
  Deserializer() = delete;
  auto deserialize() -> T = delete;
};
} // namespace spl
} // namespace luamake

#endif // !__LUAMAKE_SPIRAL_HPP
