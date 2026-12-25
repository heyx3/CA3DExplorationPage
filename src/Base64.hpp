#pragma once

#include <algorithm>
#include <array>
#include <bit>
#include <cstdint>
#include <optional>
#include <span>
#include <string_view>
#include <vector>


namespace CALevelGen
{
    //The URL-safe variant of base-64 (RFC 4648 section 5).
    //It uses '-' and '_' in place of the standard '+' and '/'.
    //Each char carries 6 bits, so every 4 chars carries 3 bytes.
    //We do not use the '=' padding, but are able to parse it anyway.
    //
    //Note that there are two remaining URL-safe characters which we don't use:
    //   '.' and '~'.
    //These make good separators between our base64 numbers.
    inline constexpr std::string_view Base64Chars =
        "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789-_";


    //Gets the number of base-64 digits needed to encode N bytes.
    inline constexpr size_t CountBase64Digits(size_t nBytes)
    {
        //Every group of 3 bytes becomes 4 digits.
        size_t nFullGroups = nBytes / 3,
               nLeftoverBytes = nBytes % 3;

        //1 leftover byte needs 2 digits, and 2 leftover bytes need 3 digits.
        size_t nLeftoverDigits = (nLeftoverBytes == 0) ? 0 : (nLeftoverBytes + 1);

        return (nFullGroups * 4) + nLeftoverDigits;
    }
    //Gets the number of bytes encoded by some base-64 text.
    //Returns null if the text has an impossible length.
    //
    //Does not check that the characters are valid; that fails on parsing instead.
    inline std::optional<size_t> CountBase64Bytes(std::string_view text)
    {
        //Our encoder doesn't write padding, but others might.
        //Ignore it.
        if (text.size() % 4 == 0)
            for (int i = 0; i < 2 && text.ends_with('='); ++i)
                text.remove_suffix(1);

        //Every group of 4 digits becomes 3 bytes.
        size_t nFullGroups = text.size() / 4,
               nLeftoverDigits = text.size() % 4;
        //One leftover digit is only 6 bits, not enough for a byte.
        if (nLeftoverDigits == 1)
            return std::nullopt;

        //2 leftover digits hold 1 byte, and 3 leftover digits hold 2 bytes.
        size_t nLeftoverBytes = (nLeftoverDigits == 0) ? 0 : (nLeftoverDigits - 1);
        return (nFullGroups * 3) + nLeftoverBytes;
    }

    //Encodes bytes as URL-safe base-64 text, without any '=' padding.
    //Appends to the output buffer.
    //Does not write a null-terminator!
    inline void EncodeBase64(std::span<const uint8_t> bytes, std::vector<char>& output)
    {
        //Don't use reserve(); it can defeat the vector's amortized growth across many small appends.
        size_t charI = output.size();
        output.resize(charI + CountBase64Digits(bytes.size()));

        //Keep a running buffer of the next bits to go in.
        //Each output char consumes 6 of those bits.
        uint32_t buffer = 0;
        int nBits = 0;
        for (uint8_t byte : bytes)
        {
            //Append to the buffer.
            buffer = (buffer << 8) | byte;
            nBits += 8;

            //Consume chars from the buffer until it needs more.
            while (nBits >= 6)
            {
                nBits -= 6;
                auto charValue = (buffer >> nBits) & 0x3f;

                output[charI] = Base64Chars[charValue];
                charI += 1;
            }
        }

        //Flush the last few bits, filling in the rest of the character with 0's.
        if (nBits > 0)
        {
            auto charValue = (buffer << (6 - nBits)) & 0x3f;
            output[charI] = Base64Chars[charValue];
            charI += 1;
        }
    }
    //Overload for 64-bit integer input.
    inline void EncodeBase64(std::span<const uint64_t> values, std::vector<char>& output)
    {
        static_assert(std::endian::native == std::endian::little);
        EncodeBase64(std::span{ reinterpret_cast<const uint8_t*>(values.data()), values.size_bytes() },
                     output);
    }



    //Decodes base-64 text into integers, with the least-significant byte of each one coming first.
    //Trailing '=' padding is allowed, but whitespace is not.
    //Any space left over in the output is filled with 0's.
    //
    //Returns false if the text is malformed or has too many bytes for the output.
    //In the malformed case, the output may have been partially written.
    //
    inline bool DecodeBase64(std::string_view text, std::span<uint64_t> output)
    {
        static constexpr uint8_t invalidChar = 0xff;
        static constexpr auto charValues = []()
        {
            std::array<uint8_t, 256> values;
            values.fill(invalidChar);
            for (size_t i = 0; i < Base64Chars.size(); ++i)
                values[static_cast<uint8_t>(Base64Chars[i])] = static_cast<uint8_t>(i);
            return values;
        }();

        auto nBytes = CountBase64Bytes(text);
        if (!nBytes || *nBytes > output.size_bytes())
            return false;

        std::ranges::fill(output, uint64_t{ 0 });

        //Drop the padding. Any other '=' will be rejected as an invalid character.
        text = text.substr(0, CountBase64Digits(*nBytes));

        //Each char provides 6 bits.
        //Once we have at least 8 bits, we can pop off a new decoded byte.
        uint32_t buffer = 0;
        int nBits = 0;
        size_t byteI = 0;
        for (char c : text)
        {
            uint8_t value = charValues[static_cast<uint8_t>(c)];
            if (value == invalidChar)
                return false;

            buffer = (buffer << 6) | value;
            nBits += 6;
            if (nBits >= 8)
            {
                nBits -= 8;
                uint64_t byte = (buffer >> nBits) & 0xff;

                size_t valueI = byteI / 8,
                       byteWithinValue = byteI % 8;
                output[valueI] |= byte << (byteWithinValue * 8);

                byteI += 1;
            }
        }

        //The encoder always leaves 0's in the unused bits, so anything else is corrupted.
        uint32_t unusedBitsMask = (1u << nBits) - 1;
        return (buffer & unusedBitsMask) == 0;
    }
    //Another overload which appends bytes into the output vector as needed.
    inline bool DecodeBase64(std::string_view text, std::vector<uint64_t>& output)
    {
        auto nBytes = CountBase64Bytes(text);
        if (!nBytes)
            return false;

        size_t oldSize = output.size(),
               nNewValues = (*nBytes + 7) / 8; //Rounded up
        output.resize(oldSize + nNewValues);
        if (!DecodeBase64(text, std::span{ output }.subspan(oldSize)))
        {
            output.resize(oldSize);
            return false;
        }
        return true;
    }
}
