#include "v8/storage/inflate.h"

#include <algorithm>
#include <array>
#include <cstring>

namespace v8::storage {
namespace {

constexpr unsigned kMaxCodeBits = 15;

void setError(std::u16string* error, const char* text) {
    if (error != nullptr) {
        *error = std::u16string(text, text + std::strlen(text));
    }
}

/// Bit-level reader for RFC 1951 streams: bits arrive least significant first.
class BitReader {
public:
    explicit BitReader(std::span<const std::uint8_t> data) : data_(data) {}

    /// Reads `count` (<= 32) bits, the first bit of the stream being the least
    /// significant bit of the result.
    bool bits(unsigned count, std::uint32_t& value) {
        if (count == 0) {
            value = 0;
            return true;
        }
        while (available_ < count) {
            if (pos_ >= data_.size()) {
                return false;
            }
            buffer_ |= static_cast<std::uint64_t>(data_[pos_++]) << available_;
            available_ += 8;
        }
        value = static_cast<std::uint32_t>(buffer_ & ((std::uint64_t{1} << count) - 1u));
        buffer_ >>= count;
        available_ -= count;
        return true;
    }

    /// Drops bits up to the next byte boundary; used by stored blocks.
    void alignToByte() {
        const unsigned drop = available_ % 8;
        buffer_ >>= drop;
        available_ -= drop;
    }

    /// Reads one whole byte; only valid when byte aligned.  Bytes that were
    /// already pulled into the bit buffer are returned first, in stream order.
    bool byte(std::uint8_t& value) {
        if (available_ >= 8) {
            value = static_cast<std::uint8_t>(buffer_ & 0xFFu);
            buffer_ >>= 8;
            available_ -= 8;
            return true;
        }
        if (pos_ >= data_.size()) {
            return false;
        }
        value = data_[pos_++];
        return true;
    }

    bool skipBytes(std::size_t count) {
        for (std::size_t i = 0; i < count; ++i) {
            std::uint8_t ignored = 0;
            if (!byte(ignored)) {
                return false;
            }
        }
        return true;
    }

private:
    std::span<const std::uint8_t> data_;
    std::size_t pos_ = 0;
    std::uint64_t buffer_ = 0;
    unsigned available_ = 0;
};

/// Canonical Huffman decoder (counts/symbols representation, as in RFC 1951
/// section 3.2.2).  Building is O(n), decoding is O(code length).
class Huffman {
public:
    bool build(const std::uint8_t* lengths, int symbolCount) {
        counts_.fill(0);
        for (int i = 0; i < symbolCount; ++i) {
            if (lengths[i] > kMaxCodeBits) {
                return false;
            }
            ++counts_[lengths[i]];
        }
        if (counts_[0] == static_cast<std::uint16_t>(symbolCount)) {
            return false; // no codes at all
        }
        // Over-subscribed sets are invalid; incomplete sets are legal (the
        // fixed distance tree is one: 30 of 32 five-bit codes are used).  A
        // missing code makes decode() fail, which the caller treats as damage.
        int left = 1;
        for (unsigned len = 1; len <= kMaxCodeBits; ++len) {
            left <<= 1;
            left -= counts_[len];
            if (left < 0) {
                return false;
            }
        }
        std::array<std::uint16_t, kMaxCodeBits + 1> offsets{};
        for (unsigned len = 1; len < kMaxCodeBits; ++len) {
            offsets[len + 1] = static_cast<std::uint16_t>(offsets[len] + counts_[len]);
        }
        for (int i = 0; i < symbolCount; ++i) {
            if (lengths[i] != 0) {
                symbols_[offsets[lengths[i]]++] = static_cast<std::uint16_t>(i);
            }
        }
        return true;
    }

    bool decode(BitReader& reader, std::uint32_t& symbol) const {
        int code = 0;
        int first = 0;
        int index = 0;
        for (unsigned len = 1; len <= kMaxCodeBits; ++len) {
            std::uint32_t bit = 0;
            if (!reader.bits(1, bit)) {
                return false;
            }
            code |= static_cast<int>(bit);
            const int count = counts_[len];
            if (code - first < count) {
                symbol = symbols_[static_cast<std::size_t>(index + (code - first))];
                return true;
            }
            index += count;
            first = (first + count) << 1;
            code <<= 1;
        }
        return false;
    }

private:
    std::array<std::uint16_t, kMaxCodeBits + 1> counts_{};
    std::array<std::uint16_t, 288> symbols_{};
};

struct LengthBase {
    std::uint16_t base;
    std::uint8_t extra;
};

constexpr std::array<LengthBase, 29> kLengthCodes{{
    {3, 0},   {4, 0},   {5, 0},   {6, 0},   {7, 0},   {8, 0},   {9, 0},   {10, 0},
    {11, 1},  {13, 1},  {15, 1},  {17, 1},  {19, 2},  {23, 2},  {27, 2},  {31, 2},
    {35, 3},  {43, 3},  {51, 3},  {59, 3},  {67, 4},  {83, 4},  {99, 4},  {115, 4},
    {131, 5}, {163, 5}, {195, 5}, {227, 5}, {258, 0},
}};

constexpr std::array<LengthBase, 30> kDistanceCodes{{
    {1, 0},     {2, 0},     {3, 0},     {4, 0},     {5, 1},     {7, 1},
    {9, 2},     {13, 2},    {17, 3},    {25, 3},    {33, 4},    {49, 4},
    {65, 5},    {97, 5},    {129, 6},   {193, 6},   {257, 7},   {385, 7},
    {513, 8},   {769, 8},   {1025, 9},  {1537, 9},  {2049, 10}, {3073, 10},
    {4097, 11}, {6145, 11}, {8193, 12}, {12289, 12}, {16385, 13}, {24577, 13},
}};

constexpr std::array<std::uint8_t, 19> kCodeLengthOrder{{
    16, 17, 18, 0, 8, 7, 9, 6, 10, 5, 11, 4, 12, 3, 13, 2, 14, 1, 15,
}};

bool inflateBlock(BitReader& reader, const Huffman& literals, const Huffman& distances,
                  std::vector<std::uint8_t>& output, std::size_t maxOutput, bool* distanceTreeEmpty,
                  std::u16string* error) {
    for (;;) {
        std::uint32_t symbol = 0;
        if (!literals.decode(reader, symbol)) {
            setError(error, "повреждён поток сжатия: не удалось прочитать символ");
            return false;
        }
        if (symbol < 256) {
            if (output.size() >= maxOutput) {
                setError(error, "распакованные данные превышают допустимый размер");
                return false;
            }
            output.push_back(static_cast<std::uint8_t>(symbol));
            continue;
        }
        if (symbol == 256) {
            return true;
        }
        if (symbol < 257 || symbol > 285) {
            setError(error, "повреждён поток сжатия: недопустимый код длины");
            return false;
        }

        const LengthBase& lengthCode = kLengthCodes[symbol - 257];
        std::uint32_t extra = 0;
        if (lengthCode.extra != 0 && !reader.bits(lengthCode.extra, extra)) {
            setError(error, "повреждён поток сжатия: обрыв на коде длины");
            return false;
        }
        const std::size_t length = static_cast<std::size_t>(lengthCode.base) + extra;

        if (distanceTreeEmpty != nullptr && *distanceTreeEmpty) {
            setError(error, "повреждён поток сжатия: ссылка без дерева расстояний");
            return false;
        }
        std::uint32_t distanceSymbol = 0;
        if (!distances.decode(reader, distanceSymbol)) {
            setError(error, "повреждён поток сжатия: не удалось прочитать расстояние");
            return false;
        }
        if (distanceSymbol >= kDistanceCodes.size()) {
            setError(error, "повреждён поток сжатия: недопустимый код расстояния");
            return false;
        }
        const LengthBase& distanceCode = kDistanceCodes[distanceSymbol];
        extra = 0;
        if (distanceCode.extra != 0 && !reader.bits(distanceCode.extra, extra)) {
            setError(error, "повреждён поток сжатия: обрыв на коде расстояния");
            return false;
        }
        const std::size_t distance = static_cast<std::size_t>(distanceCode.base) + extra;
        if (distance == 0 || distance > output.size()) {
            setError(error, "повреждён поток сжатия: расстояние за пределами данных");
            return false;
        }
        if (length > maxOutput - output.size()) {
            setError(error, "распакованные данные превышают допустимый размер");
            return false;
        }
        // Byte-wise copy: the source and destination ranges may overlap.
        std::size_t from = output.size() - distance;
        for (std::size_t i = 0; i < length; ++i) {
            output.push_back(output[from + i]);
        }
    }
}

bool buildFixedTrees(Huffman& literals, Huffman& distances) {
    std::array<std::uint8_t, 288> literalLengths{};
    for (int i = 0; i < 144; ++i) literalLengths[i] = 8;
    for (int i = 144; i < 256; ++i) literalLengths[i] = 9;
    for (int i = 256; i < 280; ++i) literalLengths[i] = 7;
    for (int i = 280; i < 288; ++i) literalLengths[i] = 8;
    std::array<std::uint8_t, 30> distanceLengths{};
    distanceLengths.fill(5);
    return literals.build(literalLengths.data(), 288) &&
           distances.build(distanceLengths.data(), 30);
}

bool buildDynamicTrees(BitReader& reader, Huffman& literals, Huffman& distances,
                       bool* distanceTreeEmpty, std::u16string* error) {
    std::uint32_t hlit = 0;
    std::uint32_t hdist = 0;
    std::uint32_t hclen = 0;
    if (!reader.bits(5, hlit) || !reader.bits(5, hdist) || !reader.bits(4, hclen)) {
        setError(error, "повреждён поток сжатия: обрыв в заголовке динамического блока");
        return false;
    }
    const int literalCount = static_cast<int>(hlit) + 257;
    const int distanceCount = static_cast<int>(hdist) + 1;
    const int codeLengthCount = static_cast<int>(hclen) + 4;
    if (literalCount > 286 || distanceCount > 30) {
        setError(error, "повреждён поток сжатия: недопустимое число кодов");
        return false;
    }

    std::array<std::uint8_t, 19> codeLengthLengths{};
    for (int i = 0; i < codeLengthCount; ++i) {
        std::uint32_t value = 0;
        if (!reader.bits(3, value)) {
            setError(error, "повреждён поток сжатия: обрыв в таблице длин кодов");
            return false;
        }
        codeLengthLengths[kCodeLengthOrder[static_cast<std::size_t>(i)]] =
            static_cast<std::uint8_t>(value);
    }
    Huffman codeLengthTree;
    if (!codeLengthTree.build(codeLengthLengths.data(), 19)) {
        setError(error, "повреждён поток сжатия: некорректное дерево длин кодов");
        return false;
    }

    std::array<std::uint8_t, 286 + 30> lengths{};
    const int total = literalCount + distanceCount;
    int index = 0;
    while (index < total) {
        std::uint32_t symbol = 0;
        if (!codeLengthTree.decode(reader, symbol)) {
            setError(error, "повреждён поток сжатия: обрыв в описании длин");
            return false;
        }
        if (symbol < 16) {
            lengths[static_cast<std::size_t>(index++)] = static_cast<std::uint8_t>(symbol);
            continue;
        }
        int repeat = 0;
        std::uint8_t value = 0;
        if (symbol == 16) {
            if (index == 0) {
                setError(error, "повреждён поток сжатия: повтор без предыдущей длины");
                return false;
            }
            std::uint32_t extra = 0;
            if (!reader.bits(2, extra)) {
                setError(error, "повреждён поток сжатия: обрыв в повторе длины");
                return false;
            }
            repeat = 3 + static_cast<int>(extra);
            value = lengths[static_cast<std::size_t>(index - 1)];
        } else if (symbol == 17) {
            std::uint32_t extra = 0;
            if (!reader.bits(3, extra)) {
                setError(error, "повреждён поток сжатия: обрыв в повторе длины");
                return false;
            }
            repeat = 3 + static_cast<int>(extra);
        } else if (symbol == 18) {
            std::uint32_t extra = 0;
            if (!reader.bits(7, extra)) {
                setError(error, "повреждён поток сжатия: обрыв в повторе длины");
                return false;
            }
            repeat = 11 + static_cast<int>(extra);
        } else {
            setError(error, "повреждён поток сжатия: недопустимый код длины кода");
            return false;
        }
        if (index + repeat > total) {
            setError(error, "повреждён поток сжатия: повтор выходит за таблицу длин");
            return false;
        }
        for (int i = 0; i < repeat; ++i) {
            lengths[static_cast<std::size_t>(index++)] = value;
        }
    }

    if (!literals.build(lengths.data(), literalCount)) {
        setError(error, "повреждён поток сжатия: некорректное дерево литералов");
        return false;
    }
    bool empty = true;
    for (int i = 0; i < distanceCount; ++i) {
        if (lengths[static_cast<std::size_t>(literalCount + i)] != 0) {
            empty = false;
            break;
        }
    }
    if (empty) {
        if (distanceTreeEmpty != nullptr) {
            *distanceTreeEmpty = true;
        }
        return true;
    }
    if (!distances.build(lengths.data() + literalCount, distanceCount)) {
        setError(error, "повреждён поток сжатия: некорректное дерево расстояний");
        return false;
    }
    return true;
}

std::uint32_t adler32(std::span<const std::uint8_t> data) {
    std::uint32_t a = 1;
    std::uint32_t b = 0;
    for (std::uint8_t byte : data) {
        a = (a + byte) % 65521u;
        b = (b + a) % 65521u;
    }
    return (b << 16) | a;
}

} // namespace

std::optional<std::vector<std::uint8_t>> inflateRaw(std::span<const std::uint8_t> input,
                                                    std::size_t maxOutput,
                                                    std::u16string* error) {
    BitReader reader(input);
    std::vector<std::uint8_t> output;
    output.reserve(std::min<std::size_t>(maxOutput, std::max<std::size_t>(64, input.size() * 4)));

    bool finalBlock = false;
    while (!finalBlock) {
        std::uint32_t finalBit = 0;
        std::uint32_t blockType = 0;
        if (!reader.bits(1, finalBit) || !reader.bits(2, blockType)) {
            setError(error, "повреждён поток сжатия: обрыв в заголовке блока");
            return std::nullopt;
        }
        finalBlock = finalBit != 0;

        if (blockType == 0) {
            reader.alignToByte();
            std::uint8_t lenLow = 0;
            std::uint8_t lenHigh = 0;
            std::uint8_t nlenLow = 0;
            std::uint8_t nlenHigh = 0;
            if (!reader.byte(lenLow) || !reader.byte(lenHigh) || !reader.byte(nlenLow) ||
                !reader.byte(nlenHigh)) {
                setError(error, "повреждён поток сжатия: обрыв в несжатом блоке");
                return std::nullopt;
            }
            const std::uint32_t length = static_cast<std::uint32_t>(lenLow) |
                                         (static_cast<std::uint32_t>(lenHigh) << 8);
            const std::uint32_t inverse = static_cast<std::uint32_t>(nlenLow) |
                                          (static_cast<std::uint32_t>(nlenHigh) << 8);
            if ((length ^ 0xFFFFu) != inverse) {
                setError(error, "повреждён поток сжатия: неверная длина несжатого блока");
                return std::nullopt;
            }
            if (length > maxOutput - output.size()) {
                setError(error, "распакованные данные превышают допустимый размер");
                return std::nullopt;
            }
            for (std::uint32_t i = 0; i < length; ++i) {
                std::uint8_t byte = 0;
                if (!reader.byte(byte)) {
                    setError(error, "повреждён поток сжатия: обрыв в несжатом блоке");
                    return std::nullopt;
                }
                output.push_back(byte);
            }
            continue;
        }

        Huffman literals;
        Huffman distances;
        bool distanceTreeEmpty = false;
        if (blockType == 1) {
            if (!buildFixedTrees(literals, distances)) {
                setError(error, "повреждён поток сжатия: не удалось построить фиксированные деревья");
                return std::nullopt;
            }
        } else if (blockType == 2) {
            if (!buildDynamicTrees(reader, literals, distances, &distanceTreeEmpty, error)) {
                return std::nullopt;
            }
        } else {
            setError(error, "повреждён поток сжатия: недопустимый тип блока");
            return std::nullopt;
        }
        if (!inflateBlock(reader, literals, distances, output, maxOutput,
                          blockType == 2 ? &distanceTreeEmpty : nullptr, error)) {
            return std::nullopt;
        }
    }
    return output;
}

std::optional<std::vector<std::uint8_t>> inflateZlib(std::span<const std::uint8_t> input,
                                                     std::size_t maxOutput,
                                                     std::u16string* error) {
    if (input.size() < 6) {
        setError(error, "повреждён поток сжатия: слишком короткий zlib-заголовок");
        return std::nullopt;
    }
    const std::uint8_t cmf = input[0];
    const std::uint8_t flg = input[1];
    if ((cmf & 0x0F) != 8) {
        setError(error, "повреждён поток сжатия: zlib поддерживает только DEFLATE");
        return std::nullopt;
    }
    if ((static_cast<unsigned>(cmf) * 256u + flg) % 31u != 0) {
        setError(error, "повреждён поток сжатия: неверная контрольная сумма заголовка");
        return std::nullopt;
    }
    if ((flg & 0x20) != 0) {
        setError(error, "поток сжатия использует предустановленный словарь, он не поддерживается");
        return std::nullopt;
    }
    const std::uint32_t expected =
        (static_cast<std::uint32_t>(input[input.size() - 4]) << 24) |
        (static_cast<std::uint32_t>(input[input.size() - 3]) << 16) |
        (static_cast<std::uint32_t>(input[input.size() - 2]) << 8) |
        static_cast<std::uint32_t>(input[input.size() - 1]);
    const std::span<const std::uint8_t> body = input.subspan(2, input.size() - 6);
    std::optional<std::vector<std::uint8_t>> result = inflateRaw(body, maxOutput, error);
    if (!result) {
        return std::nullopt;
    }
    if (adler32(*result) != expected) {
        setError(error, "повреждён поток сжатия: неверная контрольная сумма данных");
        return std::nullopt;
    }
    return result;
}

std::optional<std::vector<std::uint8_t>> inflateAuto(std::span<const std::uint8_t> input,
                                                     std::size_t maxOutput,
                                                     std::u16string* error) {
    const bool looksLikeZlib =
        input.size() >= 2 && (input[0] & 0x0F) == 8 &&
        (static_cast<unsigned>(input[0]) * 256u + input[1]) % 31u == 0;
    if (looksLikeZlib) {
        std::u16string zlibError;
        if (auto result = inflateZlib(input, maxOutput, &zlibError)) {
            return result;
        }
        if (auto raw = inflateRaw(input, maxOutput, error)) {
            return raw;
        }
        if (error != nullptr) {
            *error = zlibError;
        }
        return std::nullopt;
    }
    return inflateRaw(input, maxOutput, error);
}

} // namespace v8::storage
