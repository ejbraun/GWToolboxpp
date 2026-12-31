#include <GWCA/stdafx.h>

#include <GWCA/GameContainers/Hash.h>

namespace {
    // Tables recovered byte-for-byte from gwca.dll 4.7.2.3 (.rdata RVAs 0x3e560 and
    // 0x3e520). They are part of GWCA's local hashing ABI, not pointers into Gw.exe.
    constexpr uint32_t kByteHashTable[256] = {
        0x2eb3c21du, 0xa6f1d482u, 0xbe24628fu, 0x35699e30u, 0xc87ee224u, 0x04ba0097u, 0x791f0eafu, 0xa162d466u,
        0x685b376au, 0xf82133bau, 0x4682d46bu, 0xcb25c0c5u, 0xac3f9d22u, 0xabf17202u, 0xef987728u, 0x3e400b83u,
        0x63003108u, 0xd83f1c93u, 0x5058f507u, 0x032e9991u, 0x3518bc24u, 0x1f90d44bu, 0x92508dceu, 0x42daa15cu,
        0x5b4105a3u, 0x4d5026adu, 0x07f838b0u, 0xe8c4d2a2u, 0xf9ef4f54u, 0x1fc1a85fu, 0xb9041a40u, 0x446f6969u,
        0xacf1ee39u, 0x1828cc65u, 0xc2f6c59du, 0x2456c3c0u, 0x64f70142u, 0x9c8adb42u, 0xc76781bfu, 0x6aea07e3u,
        0xe98b14bfu, 0x7dbcb35eu, 0x6ce78c80u, 0x1e3f93deu, 0x0954feb7u, 0xb3103aefu, 0x6daac1eeu, 0x6535e301u,
        0x4a221e68u, 0x819cdd81u, 0x5378ce3bu, 0xe7348236u, 0x2c3a7bccu, 0x31c50234u, 0x745319dau, 0xf0897a0bu,
        0x5c182968u, 0x48e018f4u, 0x593e3bb6u, 0xab588c8du, 0xf1101f1fu, 0x1d36e8bcu, 0xabc7c7c9u, 0xf58aa6c8u,
        0xf75b4b98u, 0xc447b576u, 0x6e5290f2u, 0xd344edf8u, 0x5e1bcaf1u, 0xee892405u, 0x798f7609u, 0x8905cc29u,
        0x8977dedcu, 0x007850bcu, 0x0aa3114au, 0x2f61c8f2u, 0x376dfaa4u, 0x0babfc12u, 0x98e64e82u, 0xe6743711u,
        0xe26b26b6u, 0xcbb10c72u, 0x87446f8fu, 0x96e26c0du, 0xcf140831u, 0x81f69b0bu, 0x5c9df30bu, 0xb276f929u,
        0x2712c5b6u, 0x80ea90d6u, 0x8eb30322u, 0xcf7a705au, 0x57a17e8cu, 0x556a2425u, 0x15104549u, 0x5f3d549fu,
        0x5d98fdeeu, 0x9d8fa73eu, 0x9206c9efu, 0xeda0541du, 0xa3164f2du, 0x04c83543u, 0x9bb27230u, 0xee97f0bau,
        0xb6aeb38cu, 0x41ff4da7u, 0x4023ee54u, 0xecbb78bcu, 0xc2c54733u, 0x8850b63fu, 0x93bf56efu, 0xc80177d7u,
        0xe68b0c13u, 0x3c1e9d4cu, 0x5cb3eaccu, 0xf16f5795u, 0xac2b8a5cu, 0x952e466eu, 0x3095b0d5u, 0xec9d3a43u,
        0x23d8fcf7u, 0x10c7a93fu, 0x1b479fb5u, 0x3664cf8fu, 0xa514a56bu, 0xe16c4886u, 0x63828188u, 0xa47f14c1u,
        0x391c237cu, 0xfb15911fu, 0x29825a01u, 0xfc66da40u, 0xb2719f4eu, 0x7b0d1611u, 0x8f1ee7deu, 0xa6a1e77du,
        0xdfc25d30u, 0x76377036u, 0x8145db82u, 0x2300a4e9u, 0xa2417f88u, 0x1b8c6afcu, 0x68ebdc8eu, 0x48fc0c41u,
        0x040c3dcdu, 0x17f02c44u, 0xcc40b026u, 0x5089ee1eu, 0x2a594c28u, 0x0cc198ecu, 0x3f676f3du, 0xcd0aa239u,
        0x274a31a4u, 0xc6b4d4fau, 0x9480a62fu, 0xaf8862efu, 0x627ca44du, 0x572e89d3u, 0x4c05136cu, 0x60f36e8cu,
        0x7de31fefu, 0x1b97fed3u, 0xed99e2bfu, 0xa034d418u, 0xbbdb3e04u, 0x1f198b71u, 0xed45e889u, 0xf7f1b0dcu,
        0x1592b9a5u, 0x96d60f96u, 0x03d616eeu, 0xa5ef679du, 0x831d791du, 0x579d5fd1u, 0x4b44dc48u, 0x38f7a2f0u,
        0x2bf34a28u, 0xaf14318cu, 0xbd66d20au, 0x9ac72d2au, 0xc41adb95u, 0x860b2205u, 0xe0e580e7u, 0x3a06669cu,
        0x2d1a40a2u, 0x577edf60u, 0x1a37693au, 0x3e576c35u, 0xe3857565u, 0xe46e75eeu, 0x94e3625du, 0x7d1b9280u,
        0x2a0ccce1u, 0xbab36163u, 0x66e4e087u, 0x940129bbu, 0x59c197cdu, 0xb0634139u, 0xbb2964e1u, 0x17207138u,
        0xd8bd3728u, 0xb324876cu, 0x7c72fd04u, 0xbb5d9d82u, 0xd9b40236u, 0xc0045bf6u, 0xf85100edu, 0x36493582u,
        0x8d0df92au, 0xc3328368u, 0xc202e412u, 0x7ade0064u, 0xd01529c6u, 0x4445b2adu, 0x0f6fc63bu, 0xef976fc5u,
        0x709ec6beu, 0x69d31ea1u, 0x794bfeb4u, 0xb522db95u, 0x700de6dfu, 0x49098b71u, 0x38b7fa82u, 0x11eddc04u,
        0x5bb21d9fu, 0xb14bc6d4u, 0x3009d754u, 0x451f5f3du, 0xfaa58575u, 0xfb190b0du, 0x999df79fu, 0x6798a7aau,
        0x0bc434ffu, 0x429e6c15u, 0xa1ea2298u, 0x55a57b81u, 0xd7d74b8du, 0x8fecb38bu, 0x658ad588u, 0xf0190227u,
        0xbe5d2b36u, 0x62c59613u, 0xc9fedd64u, 0xadd07a1eu, 0x757a7679u, 0xd78b6dccu, 0x56f88b2cu, 0x4cc020bbu,
        0xa88b51feu, 0xf47f7691u, 0x48587eddu, 0x3fcec5dbu, 0xa7e127acu, 0x561f6161u, 0x37ab9607u, 0xfe23282bu,
    };

    constexpr uint32_t kWideHashTable[16] = {
        0x92b9a528u, 0x25d4fc88u, 0xedcbefb8u, 0x51063a80u,
        0x91341c61u, 0x0261229du, 0x726f48edu, 0xce1c088cu,
        0x76253eb5u, 0x31e3a0deu, 0xa2aad215u, 0xca7d6d27u,
        0xa5f98970u, 0x0541c365u, 0x3c14ff04u, 0x5056af4fu,
    };

    uint32_t HashByte(uint32_t current, uint8_t value)
    {
        return (kByteHashTable[current >> 24] ^ kByteHashTable[value] ^ (current >> 6)) + current;
    }
}

namespace GW {
    uint32_t Hash(const void* data, size_t size)
    {
        uint32_t result = 0x325d1eaeu;
        const auto* bytes = static_cast<const uint8_t*>(data);
        for (size_t i = 0; i < size; ++i) result = HashByte(result, bytes[i]);
        return result;
    }

    uint32_t Hash8(uint8_t data)
    {
        return HashByte(0x325d1eaeu, data);
    }

    uint32_t Hash16(uint16_t data)
    {
        uint32_t result = HashByte(0x325d1eaeu, static_cast<uint8_t>(data));
        return HashByte(result, static_cast<uint8_t>(data >> 8));
    }

    uint32_t Hash32(uint32_t data)
    {
        uint32_t result = 0x325d1eaeu;
        for (uint32_t shift = 0; shift < 32; shift += 8)
            result = HashByte(result, static_cast<uint8_t>(data >> shift));
        return result;
    }

    uint32_t HashWString(const wchar_t* string, uint32_t max_length)
    {
        uint32_t rolling = 0xe2c15c9du;
        uint32_t additive = 0x2170a28au;
        uint32_t result = 0x325d1eaeu;
        for (uint32_t i = 0; string && i < max_length && string[i]; ++i) {
            uint32_t character = static_cast<uint16_t>(string[i]);
            if (character >= L'a' && character <= L'z') character -= L'a' - L'A';
            rolling = (rolling << 3) ^ character;
            additive += kWideHashTable[rolling & 0xf];
            result ^= rolling + additive;
        }
        return result;
    }
}
