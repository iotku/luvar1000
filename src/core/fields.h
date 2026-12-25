// Names and values, such as a track's tags. A library holds millions of them, so they are packed into one piece of
// memory, which copies share.
#pragma once
#include <cstdint>
#include <initializer_list>
#include <iterator>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace lv::core {

class Fields {
public:
    using List = std::vector<std::pair<std::string, std::string>>; // to put them together or change them
    using View = std::pair<std::string_view, std::string_view>;    // valid as long as the Fields

    Fields() = default;
    Fields(const List& list) : Fields(list.data(), list.data() + list.size()) {}
    Fields(std::initializer_list<List::value_type> list) : Fields(list.begin(), list.end()) {}
    Fields(const Fields& other);
    Fields(Fields&& other) noexcept : data_(std::exchange(other.data_, nullptr)) {}
    Fields& operator=(Fields other) noexcept { std::swap(data_, other.data_); return *this; }
    ~Fields();

    class Iterator {
    public:
        using iterator_category = std::input_iterator_tag;
        using value_type = View;
        using difference_type = std::ptrdiff_t;
        using pointer = const View*;
        using reference = const View&;
        Iterator(const char* at, const char* end) : next_(at), end_(end) { ++*this; }
        reference operator*() const { return field_; }
        pointer operator->() const { return &field_; }
        Iterator& operator++();
        bool operator==(const Iterator& other) const { return at_ == other.at_; }

    private:
        const char *at_ = nullptr, *next_, *end_;
        View field_;
    };
    Iterator begin() const { return {bytes().data(), bytes().data() + bytes().size()}; }
    Iterator end() const { const char* e = bytes().data() + bytes().size(); return {e, e}; }
    bool empty() const { return !data_; }
    List list() const;
    operator List() const { return list(); }
    void emplace_back(std::string name, std::string value); // copies all of them; use a List for many
    bool operator==(const Fields& other) const { return data_ == other.data_ || bytes() == other.bytes(); }

    // For a database: names and values, each ended by a zero byte, which neither can hold.
    std::string pack() const;
    static Fields unpack(std::string_view packed);

private:
    struct Data;
    Fields(const List::value_type* from, const List::value_type* to);
    void store(const std::string& bytes);
    std::string_view bytes() const;
    Data* data_ = nullptr; // null if there are none
};

} // namespace lv::core
