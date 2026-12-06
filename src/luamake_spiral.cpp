#include "luamake_spiral.hpp"

#include "common.hpp"
#include "luamake_builtins.hpp"
#include "luamake_file.hpp"
#include "luamake_strings.hpp"

#include <array>
#include <bit>
#include <concepts>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <format>
#include <memory>
#include <span>
#include <stdexcept>
#include <string_view>
#include <type_traits>
#include <variant>
#include <vector>

#ifdef DEBUG_SPL
#include <iostream>
#endif // DEBUG_SPL

// non portable section :)
#include <endian.h>

#define STRINGIFY(A) #A

// NOTE: this is a really bad idea, but what we'll do is create an actual file
// format for this, with a header table and everything, then just have our stuff
// read/write those files, this is a bad idea, don't do this, but we will
// because i'm a bad programmer
// everything in this file format will be big endian because that seems
// professional

/*
 * magic number            version
 * [4c55414d4b45000a]     [xxxxxxxx]  [table] [rest]
 *            tag       pointer
 * [table] = [xxxxxxxx][xxxxxxxx]
 */

namespace fs = std::filesystem;

namespace luamake {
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
} // namespace luamake

namespace luamake::spl {
namespace {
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
static_assert(hto<std::endian::little>(u32{0xff32ff00}) == u32{0xff32ff00});
static_assert(hto<std::endian::big>(u8{0xff}) ==
              hto<std::endian::little>(u8{0xff}));
static_assert(hto<std::endian::big>(u16{0xffee}) == u16{0xeeff});
static_assert(hto<std::endian::big>(u16{0x16f1}) == u16{0xf116});
static_assert(hto<std::endian::big>(u32{0x12345678}) == u32{0x78563412});
static_assert(hto<std::endian::big>(u64{0x00000000000000ff}) ==
              u64{0xff00000000000000});
static_assert(hto<std::endian::big>(u64{0x123456789abcdef0}) ==
              u64{0xf0debc9a78563412});

struct ByteBuffer {
  ByteBuffer() noexcept;
  ByteBuffer(std::unique_ptr<u8[]> &&, size_t const) noexcept;
  std::unique_ptr<u8[]> buffer = nullptr;
  size_t cur = 0;
  size_t cap = 0;

  auto resize(size_t at_least = 0) -> void;

  template <class T, std::endian end = std::endian::native>
    requires std::integral<std::remove_cvref_t<T>>
  [[nodiscard]]
  auto read() -> T;

  template <class T>
  [[nodiscard]] auto readv(size_t const number) -> std::unique_ptr<T[]>;

  template <std::endian> auto write(std::integral auto) -> void;
  template <class T, std::endian> auto writev(std::span<T const> const) -> void;
  template <class T, std::endian> auto writev(std::span<T> const) -> void;

  auto check(size_t const n_bytes, std::string_view const type) -> void;
};

ByteBuffer::ByteBuffer() noexcept
    : buffer(std::make_unique<u8[]>(1 << 16)), cur(0), cap(1 << 16) {}

ByteBuffer::ByteBuffer(std::unique_ptr<u8[]> &&buffer,
                       size_t const size) noexcept
    : buffer(std::move(buffer)), cur(0), cap(size) {}

auto ByteBuffer::resize(size_t at_least) -> void {
  auto const new_cap = 3 * cap / 2 + at_least;
  auto new_buffer = std::make_unique<u8[]>(new_cap);
  memcpy(new_buffer.get(), buffer.get(), cur);
  buffer = std::move(new_buffer);
  cap = new_cap;
}

template <class T, std::endian end>
  requires std::integral<std::remove_cvref_t<T>>
[[nodiscard]]
auto ByteBuffer::read() -> T {
  check(sizeof(T), STRINGIFY(T));
  auto res = T{};
  memcpy(&res, buffer.get() + cur, sizeof(T));
  cur += sizeof(std::remove_cvref_t<T>);
  return hto<end>(res);
}

template <class T>
[[nodiscard]]
auto ByteBuffer::readv(size_t const number) -> std::unique_ptr<T[]> {
  check(number * sizeof(T), "vectorized read");
  auto res = std::make_unique<T[]>(number);
  memcpy(res.get(), buffer.get() + cur, number * sizeof(T));
  cur += number * sizeof(T);
  return res;
}

template <std::endian end = std::endian::native>
auto ByteBuffer::write(std::integral auto t) -> void {
  [[unlikely]]
  if (cur + sizeof(t) >= cap)
    resize(sizeof(t));
  auto const bswap = hto<end>(t);
  ::memcpy(buffer.get() + cur, &bswap, sizeof(t));
  cur += sizeof(t);
}

template <class T, std::endian end = std::endian::native>
auto ByteBuffer::writev(std::span<T const> const span) -> void {
  [[unlikely]]
  if (cur + sizeof(decltype(span.size())) + span.size_bytes() >= cap)
    resize(sizeof(decltype(span.size())) + span.size_bytes());
  auto const bswap = hto<end>(span.size());
  ::memcpy(buffer.get() + cur, &bswap, sizeof(decltype(span.size())));
  ::memcpy(buffer.get() + cur + sizeof(decltype(span.size())), span.data(),
           span.size_bytes());
  cur += sizeof(decltype(span.size())) + span.size_bytes();
}

// ?????
template <class T, std::endian end = std::endian::native>
auto ByteBuffer::writev(std::span<T> const span) -> void {
  [[unlikely]]
  if (cur + sizeof(decltype(span.size())) + span.size_bytes() >= cap)
    resize(sizeof(decltype(span.size())) + span.size_bytes());
  auto const bswap = hto<end>(span.size());
  ::memcpy(buffer.get() + cur, &bswap, sizeof(decltype(span.size())));
  ::memcpy(buffer.get() + cur + sizeof(decltype(span.size())), span.data(),
           span.size_bytes());
  cur += sizeof(decltype(span.size())) + span.size_bytes();
}

auto ByteBuffer::check(size_t const amount, std::string_view const type)
    -> void {
  [[unlikely]]
  if (cur + amount > cap) {
    throw std::runtime_error(std::format(
        "Attempting to read [{0:} ({0:x})] bytes for [{1:}], but not enough "
        "bytes available in buffer. Current position in buffer = [{2:}], size "
        "of buffer = [{3:}].",
        amount, type, cur, cap));
  }
}
} // namespace

// TODO: idk just move the ByteBuffer out that way we don't need to pass it to
// every ctor
template <class T> struct Serializer<std::span<T>> {
  Serializer(ByteBuffer &bytes) noexcept : bytes(bytes) {}
  auto serialize(std::span<T const>) -> void;
  ByteBuffer &bytes;
};

template <typename T>
  requires std::convertible_to<T, std::string_view>
struct Serializer<T> {
  Serializer(ByteBuffer &bytes) noexcept : bytes(bytes) {}
  auto serialize(std::string_view const) -> void;
  ByteBuffer &bytes;
};

template <class T>
auto Serializer<std::span<T>>::serialize(std::span<T const> const span)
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

template <> struct Serializer<builtins::Module::Module_t> {
  Serializer(ByteBuffer &bytes) noexcept : bytes(bytes) {}
  auto serialize(builtins::Module::Module_t const t) -> void {
    auto const mod_t =
        static_cast<std::underlying_type_t<builtins::Module::Module_t>>(t);
    bytes.write(mod_t);
  }
  ByteBuffer &bytes;
};

template <> struct Serializer<builtins::Module::DepTree> {
  Serializer(ByteBuffer &bytes) noexcept : bytes(bytes) {}
  ByteBuffer &bytes;

  auto serialize(builtins::Module::DepTree const &tree) -> void {
    auto str_serializer = Serializer<std::string_view>(bytes);
    str_serializer.serialize(tree.all_paths.view());
    // NOTE: because i'm fucking stupid with my api design, writev writes the
    // size of the array, but readv doesn't read the size :)
    // so we use that fact to have writev write tree.num_files, then manually
    // read it later maybe in a v3 i stop being dumb but that's not likely to
    // happen :)
    // bytes.write(tree.num_files);
    // NOTE: this *should* involve an
    // endian swap, but because this has size 1, it's fine and we can do this
    // writev
    static_assert(sizeof(builtins::Module::DepTree::SourceFile_t) == 1);
    bytes.writev(std::span{tree.types.get(), tree.num_files});
    for (auto &&files : std::span{tree.files.get(), tree.num_files}) {
      bytes.write(files.start);
      bytes.write(files.end);
    }
    for (auto i = size_t{}; i < tree.num_files; ++i) {
      auto const dep_size = tree.deps[i].size();
      bytes.write(dep_size);
      for (auto &&dep : tree.deps[i]) {
        bytes.write(dep);
      }
    }
    for (auto &&hashes : std::span{tree.hashes.get(), tree.num_files}) {
      bytes.write(hashes);
    }
  }
};

// NOTE: if we were writing a library, then this would be something that we
// write in the luamake_builtins file, and we just expose an api for it, not
// saying i won't do that, but for now we're just trying to make this work
// with gcc
template <> struct Serializer<builtins::Module> {
  Serializer(ByteBuffer &bytes) noexcept : bytes(bytes) {}
  auto serialize(builtins::Module const &mod) -> void {
    auto type_serializer = Serializer<builtins::Module::Module_t>(bytes);
    type_serializer.serialize(mod.type);

    auto str_serializer = Serializer<std::string_view>(bytes);
    str_serializer.serialize(mod.get_compiler());
    str_serializer.serialize(mod.get_name());
    str_serializer.serialize(mod.get_install_dir());

    auto span_serializer = Serializer<std::span<std::string_view>>(bytes);
    if (mod.type == builtins::Module::Module_t::EXE) {
      str_serializer.serialize(mod.get_exe_root());
    } else {
      span_serializer.serialize(mod.get_roots());
    }
    span_serializer.serialize(mod.get_headers());
    span_serializer.serialize(mod.get_includes());
    span_serializer.serialize(mod.get_sys_includes());
    span_serializer.serialize(mod.get_links());
    span_serializer.serialize(mod.get_sys_links());

    auto tree_serializer = Serializer<builtins::Module::DepTree>(bytes);
    tree_serializer.serialize(mod.tree);
  }

  ByteBuffer &bytes;
};

template <> struct Deserializer<std::string> {
  Deserializer(ByteBuffer &bytes) noexcept : bytes(bytes) {}
  auto deserialize() -> std::string {
    auto res = std::string();
    auto const size = bytes.read<size_t>();
    bytes.check(size * sizeof(char), "std::string");
    res.reserve(size);
    res.assign(bytes.buffer.get() + bytes.cur,
               bytes.buffer.get() + bytes.cur + size);
    bytes.cur += size * sizeof(char);
    return res;
  }
  ByteBuffer &bytes;
};

template <class T> struct Deserializer<std::vector<T>> {
  Deserializer(ByteBuffer &bytes) noexcept : bytes(bytes) {}
  auto deserialize() -> std::vector<T> {
    auto res = std::vector<T>();
    auto const size = bytes.read<size_t>();
    res.reserve(size);
    auto str_deserial = Deserializer<std::string>(bytes);
    for (auto i = size_t{}; i < size; ++i) {
      res.emplace_back(T(str_deserial.deserialize()));
    }
    return res;
  }
  ByteBuffer &bytes;
};

template <> struct Deserializer<builtins::Module::Module_t> {
  Deserializer(ByteBuffer &bytes) noexcept : bytes(bytes) {}
  auto deserialize() -> builtins::Module::Module_t {
    return static_cast<builtins::Module::Module_t>(
        bytes.read<std::underlying_type_t<builtins::Module::Module_t>>());
  }
  ByteBuffer &bytes;
};

template <> struct Deserializer<OwnedString> {
  Deserializer(ByteBuffer &bytes) noexcept : bytes(bytes) {}
  auto deserialize() -> OwnedString {
    auto const size = bytes.read<size_t>();
    bytes.check(size * sizeof(char), "OwnedString");
    auto buf = static_cast<char *>(malloc(size * sizeof(char)));
    auto res = OwnedString(buf, size);
    memcpy(res.buffer, bytes.buffer.get() + bytes.cur, size * sizeof(char));
    res.size = size;
    bytes.cur += size * sizeof(char);
    return res;
  }
  ByteBuffer &bytes;
};

template <> struct Deserializer<builtins::Module::DepTree> {
  Deserializer(ByteBuffer &bytes) noexcept : bytes(bytes) {}
  auto deserialize() -> builtins::Module::DepTree {
    auto res = builtins::Module::DepTree();
    auto owned_str_deserial = Deserializer<OwnedString>(bytes);
    res.all_paths = owned_str_deserial.deserialize();

    res.num_files = bytes.read<decltype(res.num_files)>();
    // TODO: redo all of these :)
    // NOTE: see serialize function for why this isn't ok but is
    res.types =
        bytes.readv<builtins::Module::DepTree::SourceFile_t>(res.num_files);
    res.files =
        std::make_unique<decltype(res.files)::element_type[]>(res.num_files);
    res.deps =
        std::make_unique<decltype(res.deps)::element_type[]>(res.num_files);
    res.hashes =
        std::make_unique<decltype(res.hashes)::element_type[]>(res.num_files);
    for (auto i = size_t{}; i < res.num_files; ++i) {
      res.files[i].start =
          bytes.read<decltype(decltype(res.files)::element_type::start)>();
      res.files[i].end =
          bytes.read<decltype(decltype(res.files)::element_type::start)>();
    }
    res.deps = std::make_unique<std::vector<uint>[]>(res.num_files);
    for (auto i = size_t{}; i < res.num_files; ++i) {
      auto const size = bytes.read<size_t>();
      res.deps[i] = std::vector<uint>(size);
      // res.deps[i].reserve(size);
      for (auto j = size_t{}; j < size; ++j) {
        res.deps[i][j] = bytes.read<uint>();
      }
    }
    for (auto i = size_t{}; i < res.num_files; ++i) {
      res.hashes[i] = bytes.read<decltype(res.hashes)::element_type>();
    }
    return res;
  }
  ByteBuffer &bytes;
};

template <> struct Deserializer<builtins::Module> {
  Deserializer(ByteBuffer &bytes) noexcept : bytes(bytes) {}
  auto deserialize() -> builtins::Module {
    auto mod = builtins::Module();

    auto mod_t_deserial = Deserializer<builtins::Module::Module_t>(bytes);
    mod.type = mod_t_deserial.deserialize();

    auto str_deserial = Deserializer<std::string>(bytes);
    mod.set_compiler(str_deserial.deserialize());
    mod.set_name(str_deserial.deserialize());
    mod.set_install_dir(str_deserial.deserialize());

    if (mod.type == builtins::Module::Module_t::EXE) {
      mod.set_exe_root(str_deserial.deserialize());
    }

    auto vec_deserial = Deserializer<std::vector<std::string>>(bytes);
#define FUCK_ME_IM_LAZY(x)                                                     \
  {                                                                            \
    for (auto &&foo : x) {                                                     \
      mod.add_##x(foo);                                                        \
    }                                                                          \
  }
    if (mod.type != builtins::Module::Module_t::EXE) {
      auto const root = vec_deserial.deserialize();
      FUCK_ME_IM_LAZY(root);
    }
    auto const header = vec_deserial.deserialize();
    auto const include = vec_deserial.deserialize();
    auto const sys_include = vec_deserial.deserialize();
    auto const link = vec_deserial.deserialize();
    auto const sys_link = vec_deserial.deserialize();

    FUCK_ME_IM_LAZY(header);
    FUCK_ME_IM_LAZY(include);
    FUCK_ME_IM_LAZY(sys_include);
    FUCK_ME_IM_LAZY(link);
    FUCK_ME_IM_LAZY(sys_link);

#undef FUCK_ME_IM_LAZY
    auto tree_deserial = Deserializer<builtins::Module::DepTree>(bytes);
    mod.tree = tree_deserial.deserialize();

    return mod;
  }
  ByteBuffer &bytes;
};

namespace tbl {
enum class Indices : size_t { mods, files };
enum class Tag : u64 {
  mod = hto<std::endian::big>(u64{0x4d4f44494e464f0a}),
  files = hto<std::endian::big>(u64{0x46494c45537b2a7d}),
};
struct Entry {
  Tag tag;
  u64 start;
};
} // namespace tbl
} // namespace luamake::spl

namespace luamake {
template <> struct EnumInfo<spl::tbl::Indices> {
  static auto constexpr max =
      static_cast<std::underlying_type_t<spl::tbl::Indices>>(
          spl::tbl::Indices::files);
};
} // namespace luamake

namespace luamake::spl {
struct Table : EnumArray<tbl::Entry, tbl::Indices> {
  constexpr Table() noexcept
      : EnumArray<tbl::Entry, tbl::Indices>(
            {tbl::Entry{tbl::Tag::mod, 0}, tbl::Entry{tbl::Tag::files, 0}}) {}
};

// TODO: once we get this to actually compile, add another table entry for
// compressed paths, where commonly used paths (i.e. /usr/ /<path to root
// project>/) are put into byte sequences, as a form of compression
// we'll just need everything in the file to be an absolute path, but with this
// it should make things faster (or smaller idk hopefully both)
struct MyOwnCache final : public ByteBuffer {
  // LUAMKE
  static auto constexpr magic_number =
      hto<std::endian::big>(u64{0x4c55414d4b45000a});
  static auto constexpr version = hto<std::endian::big>(u64{0});

  MyOwnCache(builtins::Module const &, std::span<std::string_view const> const);

  // will point into the buffer, just here to help with the meta data
  Table *table = nullptr;
};

MyOwnCache::MyOwnCache(builtins::Module const &mod,
                       std::span<std::string_view const> const ftc)
    : ByteBuffer() {
  write(magic_number);
  write(version);
  // TODO: do some bounds checking here, but it should be fine because default
  // size is 1 << 16, and this should be at the beginning of the buffer
  table = new (buffer.get() + cur) Table();
  cur += sizeof(Table);

  (*table)[tbl::Indices::mods].start = hto<std::endian::big>(cur);
  auto mod_cereal = Serializer<builtins::Module>(*this);
  mod_cereal.serialize(mod);

  (*table)[tbl::Indices::files].start = hto<std::endian::big>(cur);
  auto los_cereal = Serializer<std::span<std::string_view>>(*this);
  los_cereal.serialize(ftc);
}

// TODO: when we run into a situation where every object builds, but the project
// fails to link, we should only try and relink
// TODO: put this comment in the modules because that's where it's actually
// needed and where we'll have to worry about it
auto serialize(builtins::Module const &mod,
               std::span<std::string_view const> &&compiled_files,
               std::filesystem::path const &path) noexcept(false) -> void {
#if defined(DEBUG_SPL) && defined(DEBUG_MOD)
  mod.display(std::cout) << std::endl;
#endif // DEBUG
  {
    auto test = MyOwnCache(mod, compiled_files);
    auto out_file = File("./LOX_TESTING", File::WRITE | File::CREATE);
    expr_dbg(test.cur);
    out_file.write(test.buffer.get(), test.cur, 1);
    out_file.flush();
  }
  auto bytes = ByteBuffer();
  auto mod_cereal = Serializer<builtins::Module>(bytes);
  mod_cereal.serialize(mod);
  expr_dbg(bytes.cur);

  auto los_cereal = Serializer<std::span<std::string_view>>(bytes);
  los_cereal.serialize(compiled_files);
  expr_dbg(bytes.cur);

  auto outfile = File(path, File::WRITE | File::CREATE);
  // we should also add some error checking for this
  // idk what we'd do if we can't serialize, like it's not a fatel error, but
  // it's something
  if (!outfile)
    return;
  outfile.write(bytes.buffer.get(), bytes.cur, 1);
  outfile.flush();
#ifdef DEBUG_SPL
  std::cout << std::format("serialized file [{}] with [{}] bytes" LM_NL,
                           path.string(), bytes.cur);
#endif // DEBUG_SPL
}

// will also throw if there's some big error
auto deserialize(fs::path const &path)
    -> std::variant<std::pair<builtins::Module, std::vector<std::string>>,
                    std::string> {
  auto file = File(path, File::READ | File::BINARY);
  if (!file)
    return std::format("unable to open serialization file [{}]", path.string());
#ifdef DEBUG_SPL
  std::cout << std::format("deserializing file [{}]" LM_NL, path.string());
#endif // DEBUG_SPL
  auto &&[size, buffer] = file.dump_content();
  auto bytes = ByteBuffer(std::move(buffer), size);
  auto mod_decereal = Deserializer<builtins::Module>(bytes);
  auto mod = mod_decereal.deserialize();
  auto los_desereal = Deserializer<std::vector<std::string>>(bytes);
  auto los = los_desereal.deserialize();
  return std::make_pair(std::move(mod), std::move(los));
}
} // namespace luamake::spl
