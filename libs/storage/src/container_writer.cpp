#include "v8/storage/container_writer.h"

#include <algorithm>
#include <chrono>
#include <cstddef>
#include <set>

#include "v8/storage/deflate.h"

namespace v8::storage {

namespace {

constexpr std::uint32_t kPageSize = 0x200;
/// Address that means "no block": the highest value each layout reserves.
constexpr std::uint64_t kUndefined15 = 0x7fffffffULL;
constexpr std::uint64_t kUndefined16 = 0xffffffffffffffffULL;
/// 1.6 containers carry a platform prelude before the file header; all
/// addresses in the catalog, block headers and entries are relative to its end.
constexpr std::uint64_t kBase16 = 0x1359;
/// Platform data blocks are at least one disk page: a 15-byte `info` sits in a
/// 512-byte block, a 4 KiB text gets a block of its own size (замер 8.3.27).
constexpr std::uint64_t kMinDataPage = 512;

std::uint64_t undefinedValue(ContainerFormat format) {
    return format == ContainerFormat::Format16 ? kUndefined16 : kUndefined15;
}

std::uint64_t baseOffset(ContainerFormat format) {
    return format == ContainerFormat::Format16 ? kBase16 : 0;
}

void appendU16(std::vector<std::uint8_t>& out, std::uint16_t value) {
    out.push_back(static_cast<std::uint8_t>(value));
    out.push_back(static_cast<std::uint8_t>(value >> 8));
}

void appendU32(std::vector<std::uint8_t>& out, std::uint32_t value) {
    for (int shift = 0; shift < 32; shift += 8) {
        out.push_back(static_cast<std::uint8_t>(value >> shift));
    }
}

void appendU64(std::vector<std::uint8_t>& out, std::uint64_t value) {
    for (int shift = 0; shift < 64; shift += 8) {
        out.push_back(static_cast<std::uint8_t>(value >> shift));
    }
}

/// A hex field of a 1C block header. The platform writes eight lowercase
/// digits in 1.5 and sixteen uppercase digits in 1.6 (measured on real files of
/// both layouts).
void appendHex(std::vector<std::uint8_t>& out, std::uint64_t value, int width, bool uppercase) {
    static constexpr char kLower[] = "0123456789abcdef";
    static constexpr char kUpper[] = "0123456789ABCDEF";
    const char* alphabet = uppercase ? kUpper : kLower;
    char digits[16];
    for (int i = width - 1; i >= 0; --i) {
        digits[i] = alphabet[value & 0xf];
        value >>= 4;
    }
    out.insert(out.end(), digits, digits + width);
}

/// `\r\n<data_size> <page_size> <next> \r\n` — the block header of both
/// layouts; a 1.6 file differs only in the width of the hex fields.
void appendBlockHeader(std::vector<std::uint8_t>& out, ContainerFormat format,
                       std::uint64_t data_size, std::uint64_t page_size, std::uint64_t next) {
    const bool wide = format == ContainerFormat::Format16;
    const int width = wide ? 16 : 8;
    out.push_back('\r');
    out.push_back('\n');
    appendHex(out, data_size, width, wide);
    out.push_back(' ');
    appendHex(out, page_size, width, wide);
    out.push_back(' ');
    appendHex(out, next, width, wide);
    out.push_back(' ');
    out.push_back('\r');
    out.push_back('\n');
}

/// The 0x1359-byte prelude 1C 8.3.16+ writes before the 1.6 file header. It is
/// itself a complete 1.5 container (five elements: two GUIDs, `root`,
/// `version` = {80316,0} and `versions`) kept so older platform builds can
/// still read the file. The bytes are identical in every inspected 1.6 file —
/// three unrelated `.cf` files whose `version` elements report 8.3.21, 8.3.24
/// and 8.3.27 (the last one is 8.3.27 `/DumpCfg` output), SHA-256 of the 4953 bytes
/// 40380b32a85ee6773856b80f950d19fa7cd3afd4c78a83148969946b4a57df2e — so the
/// prelude is embedded verbatim instead of being generated or zero-filled.
/// The bytes matter, not just the offset: 1C 8.3.27 (`ibcmd config load`)
/// loads a container built with this prelude and rejects the same file with
/// the prelude zeroed ("Неверный формат хранилища данных").
constexpr char kStub16Hex[] =
    "ffffff7f0002000005000000000000000d0a3030303030303363203030303030"
    "323030203766666666666666200d0a2f020000ae020000ffffff7f9309000012"
    "0a0000ffffff7f310c0000700c0000ffffff7f8f0e0000d40e0000ffffff7ff3"
    "1000003a110000ffffff7f000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000d0a303030303030363020303030303030"
    "3630203766666666666666200d0af050875d5d430200f050875d5d4302000000"
    "0000330030006600660065003400630063002d0065006500660032002d003400"
    "3300370031002d0038006200320036002d003000340036003500390037006500"
    "33003700650032003200000000000d0a30303030303663362030303030303663"
    "36203766666666666666200d0abd584b8e24370edd1bf01d0a35db142052a248"
    "2da7c633f710f539c000b332fa645ef848bec2bc88cc88acf2a75d46349c2804"
    "94591445917c8f64fcf2d3cf3ff2edfbef7e4c71ad997b0f732e0e392905732e"
    "21e6225567d2c9fce55636d1da8750ec23345f3d108d1c6a4e39c498639549bc"
    "ba6e72b43da46ecfb83df8fe63bc496a554a5dc18ac690b35bf0cc398c3979f4"
    "59cb14fd727b7d7b53fac1de7e102d255324b3fa56e55f29ffe7dfffe424f47a"
    "d7f7fadfffbd42f8c5955e86bdf8cb78b7e1c5abbcf4945f8e3dd0fb0a13f8a6"
    "ab684994835269210fc9c15292d0945a325167eab774ab63f5e6be42690a316b"
    "2d983285b164aa792ada0bc4e2e3137ee7717cbe7cffdd7efaee97f8e50f9f9f"
    "d1756b33f591460b8d3a7ce83683cdb170119669f0b0e4f9394d9f13da0cbfff"
    "ddcdbfc1d0f7ab6f78d43713b298a89c366e97f89b0d3840f0fa0fb84da3ad81"
    "f4e9de67c86c3578d214a236699a7dce4a37da73e4db19c09f134ba7933698e6"
    "edf9b01a942069d51ca62c0db901e6d6290626f36144bd4dbad57ddfeb1b80b5"
    "dbff17b7d3c5edf1da7ebeb63d5ddb2ed7b6976bdbf5da76bb18b9ab91bf183a"
    "bae83dbae83ebaeabf8bc0e3abc8b9183fbe183fbe883dce17f75f042f5fcc3f"
    "be987ffcccbfbdf06c2a782bf1f7c2497f7fc1fc641fb1d7d57b9dda8dbcd7ad"
    "7395ce959cab72aef45cd9b9aae78ae273f9d44d4fe5f4d4444f55f4d4454f65"
    "fc54c6ef0c7d2ae3a7a9b8ceb97c9acdcfd3f8791adbe6a923e4f1b1e47b19af"
    "9a8a470eb5b71ef24c0bcd357260a459d11837afd91e6a62b7dab572a0d2d3d6"
    "c84bf05a1cbe96e86d4674e9e310c57060d59040c263132da1a5ae4f51d5728a"
    "aed563edc15686018a99c233e1eb902e8d9986d6d3c33eda320943da40eb5a29"
    "b86310682dce3929d5287c888ad62c2585de27b4d282019630ae7424b8d726de"
    "e9f464c7fc922df49a2c64191167a3d18f8421a3293bd13c32250e913c3c4826"
    "3465ab70b08a99044d75197d4d67ef87a82e5eadb6e0ace59c7ae4e3d4f310ad"
    "3ec6c254113b2cccc21e2aa689306aed0baa79911fa25372cc0de3c55cb0b5a3"
    "216c8328547886c76a3d773b4515f3169afd58f44f42908be73eaa8635282107"
    "d075366f1c12ec1a5a2aac39b4e6696ca361d05b39638e100fbe4d148d3dc101"
    "eaa31f1e10b36c18ad422a13a350841bcc004d34aed373951ac7e1011d7de434"
    "6a68bd49c81583a44bae812cf32c0d87f6758050b4e786c883a96000ae8cb110"
    "21561cc5651158ebb0d58a684c3c836ac6cc33092368f216648c32ad2d573bb4"
    "3e66d4f9d519953e3545edfada928c048c2171419c525e387a6a985947195c92"
    "f5f438bac72cb1d6192879c585bc843a2406cc913172e4aa67faf58ef152ab05"
    "eda0ea5c08a23a382800e0ea5d480e519c116b598effc9069505df2ec001e7c7"
    "ac4a484dbff3c08315eaeab844c3ad8cf9f0c08682683123e244abde89f19852"
    "1e6c0a8b58524e416374c40e045209f7edd53a288522b47c6e46c15c283b2310"
    "5c6e113c00147f1d3ab1d0c07c8d9822fef0489ca10a52620e451a27f8dcf221"
    "aa135f9059a68b0ef602edfc0e7b51a2943952580557da45ff083ad4456773e4"
    "5842bee6ec09568f19a62ffc5cd4e1f0836716352198b91c66668f826b61ac1b"
    "7d4bc84c9c4ea64da5d94c19e16dc022f08ee16ff808961c1948aa55f5c42eb1"
    "0f95a0e45be516e0a17709ecd18bacba5a3c0c2809225b88b94efe3a231837c2"
    "761ccb1c37a605c982a502651c05fe9476daea05ff6e48752af94fb42243e17c"
    "284c02ac7f5d7459162203801459558cc108bd0436190cba77ae87685f190100"
    "2525f53373e3fa98b9775190ac4545a0503fe0ac2d614da88654b720acc592f9"
    "44c5031833154375a010db9e62dc817eb05a5d294bcdabbab71313f1e8310898"
    "18a980ed188c932b220e6adcde940dee35b2547493f7066aafeb36751a6e8bf2"
    "0404e21e06aa0a06a6f4d99de33cb368cc39aadbe6b402ba58e0ac8c32d03936"
    "9465f8662f41ef803d26e17c704f67e0bf610562408d134191f1e292fcd7982e"
    "a9880c6d219923fc08fd4ef0505147828682c2f2b43e45a718114c0405d62bf0"
    "d726c2dadd7a3370a296235b17cc376d164a9e207a999b6274089eda1c0d9088"
    "533f582f842d322ccc96c163b1a03135b420c6554825a2f39cbff57ec6050114"
    "0e115506a8ec15b40062d2d5274201a66befed9f252501702829c81a92c127ae"
    "0c1cbb808f110139ec07fda30083ac6573a6a162544729804a076f16cb8d3ed8"
    "3f8b91f156ff38217b9225785f4191b1d34c49112dfdb5f79b8383b5c02b756e"
    "0d4983f513677a37f42e13d91f7dd77f7f63ca0a00a26ad59e36aed8dec42e41"
    "564498d49cd398f2c1a4dd51fbbbb9c78fff070d0a3030303030303630203030"
    "303030303630203766666666666666200d0af050875d5d430200f050875d5d43"
    "020000000000610065003300630064003300640061002d006100310063003000"
    "2d0034006200380065002d0038006500640066002d0034006400320035006500"
    "3800350033006100350034006500000000000d0a303030303030363720303030"
    "3030323030203766666666666666200d0a7bbf7b7fb5a10e2f57b50188300211"
    "863a063a89a9c6c929c62989ba8986c906ba264916a9ba16a92969ba262946a6"
    "a916a6c689a626a9b53a4a17165c6cbed878b1f1c2ae0b3b2eec5482e8562a2a"
    "55c290022a56029a0b8450a08b8580815ab019b53a06b5000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "00000000000000000000000000000000000d0a30303030303032302030303030"
    "30303230203766666666666666200d0af050875d5d430200f050875d5d430200"
    "0000000072006f006f007400000000000d0a3030303030303839203030303030"
    "323030203766666666666666200d0a7bbf7b7fb5918eb1415a5aaa4972b26e6a"
    "6a9a91ae89b1b9a1ae45929199ae818999a9a579aab179aa91914e86a9a9be6f"
    "7aaa519aaf5b554960b15b6671588e87714444a453be7e625a4659446161716a"
    "aaa98977a6b1b7b97b61566a5a706949a869a69b8ba9bb5b44b2112f2f97a35f"
    "95b9bb4f6aa6654aa9a187516a69a4a75f7860baad6d2d000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000d0a303030303030323620303030303030"
    "3236203766666666666666200d0af050875d5d430200f050875d5d4302000000"
    "0000760065007200730069006f006e00000000000d0a30303030303031612030"
    "30303030323030203766666666666666200d0a7bbf7b7f352f57b591a1998e81"
    "0e906161600c62d6f27281100000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "000000000000000000000000000000000000000d0a3030303030303238203030"
    "303030303238203766666666666666200d0af050875d5d430200f050875d5d43"
    "020000000000760065007200730069006f006e007300000000000d0a30303030"
    "30306532203030303030323030203766666666666666200d0a3dcf3f4e063008"
    "87e1bb742e4981d23fc7010a898b5ff2695c8c2773f0485ec14e6e0c4fc2fbfb"
    "fdfef9c43a6a29d5da46754e68e80c3d8cc154158c6513a9a9fba9855b667477"
    "884882ce1361190d687dc89ec133884a9de3b8ec46c0d416f43df52a333099b6"
    "d0fb76925a34d80f1f05456fd06d05ac3809fd90c41256e9512a2e0cc434683e"
    "06f42e743dfbbd08cf6e2c63682dcfc7e3bd540ef2a91b619cbc962c40b76c68"
    "3145fa54248f5a3ee2f9f6f2782d9526de5c47909978dfee9bb25120e368e608"
    "4ef27ffe767d1c0fd30e7bc40d4e9eb0ef6830f221a69329f3eb0f0000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "0000000000000000000000000000000000000000000000000000000000000000"
    "00000000000000000000000000000000000000000000000000"
;
static_assert(sizeof(kStub16Hex) == kBase16 * 2 + 1, "the 1.6 prelude must be 0x1359 bytes");

std::vector<std::uint8_t> platformStub16() {
    const auto nibble = [](char ch) -> std::uint8_t {
        return static_cast<std::uint8_t>(ch <= '9' ? ch - '0' : (ch | 0x20) - 'a' + 10);
    };
    std::vector<std::uint8_t> bytes;
    bytes.reserve(kBase16);
    for (std::size_t i = 0; i + 1 < sizeof(kStub16Hex); i += 2) {
        bytes.push_back(static_cast<std::uint8_t>((nibble(kStub16Hex[i]) << 4) |
                                                  nibble(kStub16Hex[i + 1])));
    }
    return bytes;
}

/// 1C timestamps count 100 microsecond units since 0001-01-01.
std::uint64_t currentTicks() {
    const auto now = std::chrono::system_clock::now().time_since_epoch();
    const auto msSinceEpoch = std::chrono::duration_cast<std::chrono::milliseconds>(now).count();
    return static_cast<std::uint64_t>(msSinceEpoch) * 10 + 621355968000000ULL;
}

std::uint64_t entrySize(ContainerFormat format) {
    return format == ContainerFormat::Format16 ? 24 : 12;
}

} // namespace

std::vector<std::uint8_t> buildContainer(ContainerFormat format,
                                         const std::vector<ContainerWriteElement>& elements,
                                         std::u16string* error) {
    if (format != ContainerFormat::Format15 && format != ContainerFormat::Format16) {
        if (error != nullptr) {
            *error = u"Неизвестный формат контейнера: поддерживаются только 1.5 и 1.6";
        }
        return {};
    }
    const bool wide = format == ContainerFormat::Format16;
    const std::uint64_t undefined = undefinedValue(format);
    const std::uint64_t base = baseOffset(format);

    std::set<std::u16string> names;
    for (const ContainerWriteElement& element : elements) {
        if (element.name.empty()) {
            if (error != nullptr) {
                *error = u"У элемента контейнера нет имени";
            }
            return {};
        }
        if (!names.insert(element.name).second) {
            if (error != nullptr) {
                *error = u"Элемент «" + element.name + u"» встречается в контейнере дважды";
            }
            return {};
        }
        if (element.payload.size() > undefined / 2) {
            if (error != nullptr) {
                *error = u"Элемент «" + element.name + u"» слишком велик для одного блока";
            }
            return {};
        }
    }

    std::vector<std::uint8_t> out;
    if (wide) {
        const std::vector<std::uint8_t> stub = platformStub16();
        out.insert(out.end(), stub.begin(), stub.end());
        // 20-byte file header: next free page (none), page size, storage
        // revision, reserved. 1C writes the number of catalog entries as the
        // revision in fresh 1.6 files: the 8.3.27 `/DumpCfg` fixture with 32
        // elements and the 101077-element ERP `.cf` carry 32 and 101077.
        // The 1.5 path keeps its historical constant 1.
        appendU64(out, undefined);
        appendU32(out, kPageSize);
        appendU32(out, static_cast<std::uint32_t>(
                           std::min<std::size_t>(elements.size(), 0xffffffffULL)));
        appendU32(out, 0);
    } else {
        appendU32(out, static_cast<std::uint32_t>(undefined));
        appendU32(out, kPageSize);
        appendU32(out, 1);
        appendU32(out, 0);
    }

    const std::uint64_t tableSize = elements.size() * entrySize(format);
    if (tableSize > undefined) {
        if (error != nullptr) {
            *error = u"Слишком много элементов для одного контейнера";
        }
        return {};
    }
    appendBlockHeader(out, format, tableSize, tableSize, undefined);
    const std::size_t tableOffset = out.size();
    out.resize(out.size() + static_cast<std::size_t>(tableSize), 0);

    const std::uint64_t ticks = currentTicks();
    std::vector<std::uint8_t> header;
    for (std::size_t index = 0; index < elements.size(); ++index) {
        const ContainerWriteElement& element = elements[index];

        header.clear();
        appendU64(header, ticks);
        appendU64(header, ticks);
        appendU32(header, 0);
        for (const char16_t ch : element.name) {
            appendU16(header, static_cast<std::uint16_t>(ch));
        }
        appendU16(header, 0);
        // Платформа выравнивает тело заголовка по четыре байта.
        while (header.size() % 4 != 0) {
            header.push_back(0);
        }

        std::vector<std::uint8_t> payload = element.payload;
        if (element.compress && !payload.empty()) {
            payload = deflateStored(payload);
        }

        const std::uint64_t headerAddress = static_cast<std::uint64_t>(out.size()) - base;
        appendBlockHeader(out, format, header.size(), header.size(), undefined);
        out.insert(out.end(), header.begin(), header.end());

        std::uint64_t dataAddress = undefined;
        if (!payload.empty()) {
            const std::uint64_t page = std::max<std::uint64_t>(payload.size(), kMinDataPage);
            dataAddress = static_cast<std::uint64_t>(out.size()) - base;
            appendBlockHeader(out, format, payload.size(), page, undefined);
            out.insert(out.end(), payload.begin(), payload.end());
            out.resize(out.size() + static_cast<std::size_t>(page - payload.size()), 0);
        }

        // The table is written last: addresses are known only now.
        std::size_t slot = tableOffset + index * entrySize(format);
        std::vector<std::uint8_t> entry;
        // Третье поле записи — терминатор: читатели (и платформа) считают
        // элемент живым только при значении «нет значения».
        if (wide) {
            appendU64(entry, headerAddress);
            appendU64(entry, dataAddress);
            appendU64(entry, undefined);
        } else {
            appendU32(entry, static_cast<std::uint32_t>(headerAddress));
            appendU32(entry, static_cast<std::uint32_t>(dataAddress));
            appendU32(entry, static_cast<std::uint32_t>(undefined));
        }
        std::copy(entry.begin(), entry.end(), out.begin() + static_cast<std::ptrdiff_t>(slot));
    }
    return out;
}

} // namespace v8::storage
