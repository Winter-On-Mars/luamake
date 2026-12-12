#ifndef __LUAMAKE_COMMON_HPP
#define __LUAMAKE_COMMON_HPP

#include <array>
#include <cstdint>
#include <cstdio>
#include <string_view>

// TODO: add fmt as a subproject, that way we can used their color system to
// have color in the terminal for displaying errors on all platforms

#if defined(_WIN32)
#define LM_NL "\r\n"
#elif defined(__unix__)
#define LM_NL "\n"
#elif defined(__MACH__)
#define LM_NL "\n"
#else
#warning ("new line macro defined, you can help the project by adding another header guard and defining it");
#define LM_NL ""
#endif

// color things for error messages/ warnings
#ifdef NO_TERM_COLOR
#define LM_ERROR
#define LM_WARNING
#define LM_DBG
#define LM_NORMAL
#else
#if defined(__unix__) || defined(__MACH__)
#define LM_ERROR "\033[0;31m"   // red
#define LM_WARNING "\033[0;33m" // yellow
#define LM_HELP "\033[0;32m"    // blue (should change to green)
#define LM_NORMAL "\033[0;0m"   // resets
#else
#define LM_ERROR
#define LM_WARNING
#define LM_DBG
#define LM_NORMAL
#endif
#endif

#define error_message(msg)                                                     \
  fprintf(stderr, LM_ERROR "Fatel Error:" LM_NORMAL " " msg LM_NL)
#define ferror_message(msg, ...)                                               \
  fprintf(stderr, LM_ERROR "Fatel Error:" LM_NORMAL " " msg LM_NL, __VA_ARGS__)
#define warning_message(msg)                                                   \
  fprintf(stderr, LM_WARNING "Warning:" LM_NORMAL " " msg LM_NL)
#define fwarning_message(msg, ...)                                             \
  fprintf(stderr, LM_WARNING "Warning:" LM_NORMAL " " msg LM_NL, __VA_ARGS__)

#define ASSERT_ERROR(expr)                                                     \
  if ((expr)) {                                                                \
    fprintf(stderr, LM_ERROR "Fatel Error:" LM_NORMAL " " #expr LM_NL);        \
    assert(false);                                                             \
  }

#ifdef DEBUG
#define fn_print()                                                             \
  struct __print final {                                                       \
    __print() noexcept {                                                       \
      fprintf(stderr, "\t" LM_HELP "calling" LM_NORMAL " [%s]" LM_NL,          \
              __PRETTY_FUNCTION__);                                            \
      fflush(stderr);                                                          \
    }                                                                          \
    ~__print() noexcept {                                                      \
      fprintf(stderr, "\t\t" LM_HELP "exiting" LM_NORMAL " [%s]" LM_NL,        \
              __PRETTY_FUNCTION__);                                            \
      fflush(stderr);                                                          \
    }                                                                          \
  } ____ {                                                                     \
  }

#define expr_dbg(expr)                                                         \
  do {                                                                         \
    auto const _expr_res = (expr);                                             \
    std::cerr << LM_HELP "[expr] " LM_NORMAL #expr " = " << _expr_res << '\n'; \
  } while (false);
#else
#define fn_print()
#define expr_dbg(expr)
#endif // DEBUG

// NOTE: this is a fucking horrible way of going about this, but it's the only
// way i can think of using c++ :)
#ifdef DEBUG
#define LM_CXPR
#define LM_CXPR_DEF(...)
#define LM_CXPR_DEF_IMPL(...) __VA_ARGS__

#define LM_DBG(...) __VA_ARGS__
#else
#define LM_CXPR constexpr
#define LM_CXPR_DEF(...) constexpr __VA_ARGS__
#define LM_CXPR_DEF_IMPL(...)

#define LM_DBG(...)
#endif // DEBUG

#define LM_STRINGIFY(A) #A

namespace luamake {
[[noreturn]] auto unreachable() noexcept -> void;

static_assert(sizeof(unsigned char) == 1);
using u8 = unsigned char;
using u16 = std::uint16_t;
using u32 = std::uint32_t;
using u64 = std::uint64_t;

using i8 = std::int8_t;
using i16 = std::int16_t;
using i32 = std::int32_t;
using i64 = std::int64_t;

namespace os {
auto call(std::string_view const) noexcept -> int;
} // namespace os

// stolen (and slightly modified from)
// https://stackoverflow.com/a/69302415
// with some ideas from
// https://github.com/arturbac/simple_enum
template <class T> struct EnumInfo {};

// NOTE: +1 because ...
template <class T, class Enum>
struct EnumArray : std::array<T, EnumInfo<Enum>::max + 1> {
  static auto constexpr max = EnumInfo<Enum>::max + 1;
  using value_type = T;
  using reference = value_type &;
  using const_reference = value_type const &;
  static_assert(
      std::same_as<value_type, typename ::std::array<T, max>::value_type>);

  auto constexpr operator[](Enum e) -> reference {
    return ::std::array<T, max>::operator[](
        static_cast<std::underlying_type_t<Enum>>(e));
  }
  auto constexpr operator[](Enum e) const -> const_reference {
    return ::std::array<T, max>::operator[](
        static_cast<std::underlying_type_t<Enum>>(e));
  }
};

template <std::endian endian>
auto constexpr hto(std::integral auto x) -> decltype(x) {
  if constexpr (endian == std::endian::native) {
    return x;
  }

  if constexpr (sizeof(decltype(x)) == 1) {
    return x;
  }
  if constexpr (sizeof(decltype(x)) == 2) {
    return decltype(x)((x & 0xff00) >> 8) | decltype(x)((x & 0x00ff) << 8);
  }
  if constexpr (sizeof(decltype(x)) == 4) {
    return decltype(x)((x & 0xff000000) >> 24) |
           decltype(x)((x & 0x00ff0000) >> 8) |
           decltype(x)((x & 0x0000ff00) << 8) |
           decltype(x)((x & 0x000000ff) << 24);
  }
  if constexpr (sizeof(decltype(x)) == 8) {
    return decltype(x)((x & 0xff00000000000000) >> 56) |
           decltype(x)((x & 0x00ff000000000000) >> 40) |
           decltype(x)((x & 0x0000ff0000000000) >> 24) |
           decltype(x)((x & 0x000000ff00000000) >> 8) |
           decltype(x)((x & 0x00000000ff000000) << 8) |
           decltype(x)((x & 0x0000000000ff0000) << 24) |
           decltype(x)((x & 0x000000000000ff00) << 40) |
           decltype(x)((x & 0x00000000000000ff) << 56);
  }
  throw;
}

// my machine is little endian
static_assert(hto<std::endian::little>(u32{0xff32ff00}) == u32{0xff32ff00},
              "your machine must be big endian, you can remove this then "
              "compile again(?)");
static_assert(hto<std::endian::big>(u8{0xff}) ==
              hto<std::endian::little>(u8{0xff}));
static_assert(hto<std::endian::big>(u16{0xffee}) == u16{0xeeff});
static_assert(hto<std::endian::big>(u16{0x16f1}) == u16{0xf116});
static_assert(hto<std::endian::big>(u32{0x12345678}) == u32{0x78563412});
static_assert(hto<std::endian::big>(u64{0x00000000000000ff}) ==
              u64{0xff00000000000000});
static_assert(hto<std::endian::big>(u64{0x123456789abcdef0}) ==
              u64{0xf0debc9a78563412});
} // namespace luamake

#endif
