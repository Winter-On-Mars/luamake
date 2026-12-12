#include "luamake_spiral.hpp"

#include "common.hpp"
#include "luamake_builtins.hpp"
#include "luamake_file.hpp"
#include "luamake_strings.hpp"

#include <bit>
#include <cstddef>
#include <cstring>
#include <filesystem>
#include <format>
#include <memory>
#include <span>
#include <string_view>
#include <type_traits>
#include <variant>
#include <vector>

#ifdef DEBUG_SPL
#include <iostream>
#endif // DEBUG_SPL

// non portable section :)
#include <endian.h>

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
namespace luamake::spl {
template <> struct Deserializer<std::string> {
  Deserializer(ByteBuffer &bytes) noexcept : bytes(bytes) {}
  auto deserialize() -> std::string {
    auto res = std::string();
    auto const size = bytes.read<size_t>();
    bytes.check(size * sizeof(char), "std::string");
    res.reserve(size);
    res.assign(bytes.bytes.get() + bytes.size,
               bytes.bytes.get() + bytes.size + size);
    bytes.size += size * sizeof(char);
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
    ::memcpy(res.buffer, bytes.bytes.get() + bytes.size, size * sizeof(char));
    res.size = size;
    bytes.size += size * sizeof(char);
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
  table = new (bytes.get() + size) Table();
  size += sizeof(Table);

  (*table)[tbl::Indices::mods].start = hto<std::endian::big>(size);
  // auto mod_cereal = Serializer<builtins::Module>(*this);
  // mod_cereal.serialize(mod);

  (*table)[tbl::Indices::files].start = hto<std::endian::big>(size);
  auto los_cereal = Serializer<std::vector<std::string_view>>(*this);
  los_cereal.serialize(ftc);
}

// TODO: when we run into a situation where every object builds, but the project
// fails to link, we should only try and relink
// TODO: put this comment in the modules because that's where it's actually
// needed and where we'll have to worry about it
/*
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
*/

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
