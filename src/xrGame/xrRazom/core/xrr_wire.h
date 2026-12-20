#pragma once

#include <bit>
#include <cstddef>
#include <cstdint>
#include <limits>
#include <span>
#include <string_view>
#include <utility>
#include <vector>

namespace xrr
{
using WireBytes = std::vector<std::uint8_t>;

// GNS can send at most 512 KiB per message.
inline constexpr std::size_t max_wire_message_size = 512 * 1024;

class WireWriter
{
public:
    explicit WireWriter(std::size_t limit = max_wire_message_size) : limit_(limit) {}

    void u8(std::uint8_t value) { number(value); }
    void u16(std::uint16_t value) { number(value); }
    void u32(std::uint32_t value) { number(value); }
    void s32(std::int32_t value) { u32(static_cast<std::uint32_t>(value)); }
    void u64(std::uint64_t value) { number(value); }
    void f32(float value) { u32(std::bit_cast<std::uint32_t>(value)); }

    void string(std::string_view value)
    {
        if (value.size() > std::numeric_limits<std::uint16_t>::max() || !has_space(2 + value.size()))
        {
            good_ = false;
            return;
        }
        u16(static_cast<std::uint16_t>(value.size()));
        for (const unsigned char byte : value)
            bytes_.push_back(byte);
    }

    void bytes(std::span<const std::uint8_t> value)
    {
        if (!has_space(value.size()))
        {
            good_ = false;
            return;
        }
        bytes_.insert(bytes_.end(), value.begin(), value.end());
    }

    bool good() const { return good_; }
    WireBytes take() && { return std::move(bytes_); }

private:
    bool has_space(std::size_t size) const
    {
        return good_ && size <= limit_ - bytes_.size();
    }

    template <class UInt>
    void number(UInt value)
    {
        if (!has_space(sizeof value))
        {
            good_ = false;
            return;
        }
        for (std::size_t i = 0; i < sizeof value; ++i)
        {
            bytes_.push_back(static_cast<std::uint8_t>(value));
            value = static_cast<UInt>(value >> 8);
        }
    }

    WireBytes bytes_;
    std::size_t limit_;
    bool good_ = true;
};

class WireReader
{
public:
    explicit WireReader(std::span<const std::uint8_t> bytes) : bytes_(bytes) {}

    std::uint8_t u8() { return number<std::uint8_t>(); }
    std::uint16_t u16() { return number<std::uint16_t>(); }
    std::uint32_t u32() { return number<std::uint32_t>(); }
    std::int32_t s32() { return static_cast<std::int32_t>(u32()); }
    std::uint64_t u64() { return number<std::uint64_t>(); }
    float f32() { return std::bit_cast<float>(u32()); }

    std::string_view string()
    {
        const auto size = u16();
        const auto bytes = this->bytes(size);
        return bytes.empty() ? std::string_view{} :
            std::string_view(reinterpret_cast<const char*>(bytes.data()), bytes.size());
    }

    std::size_t remaining() const { return bytes_.size(); }
    bool good() const { return good_; }
    bool finished() const { return good_ && bytes_.empty(); }

    std::span<const std::uint8_t> bytes(std::size_t size)
    {
        if (!good_ || size > bytes_.size())
        {
            good_ = false;
            return {};
        }
        const auto result = bytes_.first(size);
        bytes_ = bytes_.subspan(size);
        return result;
    }

private:
    template <class UInt>
    UInt number()
    {
        const auto bytes = this->bytes(sizeof(UInt));
        UInt value = 0;
        for (std::size_t i = bytes.size(); i > 0; --i)
            value = static_cast<UInt>((value << 8) | bytes[i - 1]);
        return value;
    }

    std::span<const std::uint8_t> bytes_;
    bool good_ = true;
};
}
