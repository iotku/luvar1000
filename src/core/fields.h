// What a library holds for each of its many tracks: names and values, such as tags, and paths. Packed into blocks that
// many tracks share, as millions of small pieces of memory would take several times as much and leave gaps when freed.
#pragma once
#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <memory>
#include <string>
#include <string_view>
#include <unordered_map>
#include <utility>
#include <vector>

namespace lv::core {

struct Block; // stays as long as something refers to it

// A place in a block.
class Packed {
public:
    Packed() = default;
    Packed(const Packed& other);
    Packed(Packed&& other) noexcept : ptr_(std::exchange(other.ptr_, nullptr)) {}
    Packed& operator=(Packed other) noexcept { std::swap(ptr_, other.ptr_); return *this; }
    ~Packed();
    bool empty() const { return !ptr_; }

protected:
    friend class Packer;
    explicit Packed(const char* ptr) : ptr_(ptr) {} // takes over one use
    Block* block() const;
    const char* base() const;
    const char* own() const;
    const char* shared() const;
    const char* raw() const { return ptr_; }

private:
    const char* ptr_ = nullptr;
};
static_assert(sizeof(Packed) == sizeof(void*));

class Fields : public Packed {
public:
    using List = std::vector<std::pair<std::string, std::string>>; // to put them together or change them
    using View = std::pair<std::string_view, std::string_view>;    // valid as long as the Fields

    Fields() = default;
    Fields(const List& list);
    Fields(std::initializer_list<List::value_type> list) : Fields(List(list)) {}

    class Iterator {
    public:
        using iterator_category = std::input_iterator_tag;
        using value_type = View;
        using difference_type = std::ptrdiff_t;
        using pointer = const View*;
        using reference = const View&;
        Iterator() = default;
        Iterator(const char* base, const char* at, const char* shared) : base_(base), next_(at), shared_(shared) { ++*this; }
        reference operator*() const { return field_; }
        pointer operator->() const { return &field_; }
        Iterator& operator++();
        bool operator==(const Iterator& other) const { return at_ == other.at_; }

    private:
        const char *base_ = nullptr, *at_ = nullptr, *next_ = nullptr, *shared_ = nullptr;
        View field_;
    };
    Iterator begin() const;
    Iterator end() const;
    List list() const;
    operator List() const { return list(); }
    void emplace_back(std::string name, std::string value); // copies all of them; use a List for many
    bool operator==(const Fields& other) const;

    // For a database: names and values, each ended by a zero byte, which neither can hold.
    std::string pack() const;
    static Fields unpack(std::string_view packed);

private:
    friend class Packer;
    using Packed::Packed;
    Fields(Packed p) : Packed(std::move(p)) {}
};

// A file's path. Made anew for each use, so keep it in a string to use it repeatedly.
class Path : public Packed {
public:
    Path() = default;
    Path(const std::string& path);
    Path(const char* path) : Path(std::string(path)) {}
    std::string str() const;
    operator std::string() const { return str(); }
    size_t rfind(char c) const { return str().rfind(c); }
    std::string substr(size_t from, size_t count = std::string::npos) const { return str().substr(from, count); }
    bool operator==(const Path& other) const { return raw() == other.raw() || str() == other.str(); }
    bool operator==(const std::string& other) const { return str() == other; }
    bool operator==(const char* other) const { return str() == other; }
    friend std::string operator+(std::string a, const Path& b) { return a += b.str(); }
    friend std::string operator+(const Path& a, std::string_view b) { return a.str().append(b); }

private:
    friend class Packer;
    Path(Packed p) : Packed(std::move(p)) {}
};

// Packs what belongs together, best in the order of the paths: what tracks of an album have in common is then kept once.
class Packer {
public:
    explicit Packer(uint32_t size = 64 * 1024) : size_(size) {} // of a block
    Packer(const Packer&) = delete;
    Packer& operator=(const Packer&) = delete;
    ~Packer() { finish(); }
    Fields fields(std::string_view packed); // from Fields::pack()
    Path path(const std::string& path);

private:
    Packed writeEntry(uint32_t commonAt, std::string_view own);
    void finish();
    const uint32_t size_;
    Block* block_ = nullptr;
    uint32_t used_ = 0, room_ = 0;
    std::unordered_map<std::string, uint32_t> common_;    // encoded common fields in this block
    std::unordered_map<std::string, uint32_t> folders_;   // path folders in this block
    std::unordered_map<std::string, uint32_t> fieldPool_; // individual encoded fields in this block (< 0xFFFF)
    std::unordered_map<std::string, uint32_t> whole_;     // identical entries in this block
};

} // namespace lv::core
