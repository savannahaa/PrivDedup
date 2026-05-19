#pragma once

#include <cstddef>
#include <cstdint>
#include <stdexcept>

namespace paperdedup {

class Field {
public:
    using u64 = std::uint64_t;
    using u128 = unsigned __int128;

    static constexpr u64 MOD64 = 0xffffffffffffffc5ULL; // 2^64 - 59

    static void configureElementBits(std::size_t bits)
    {
        if (bits != 64) {
            throw std::invalid_argument("element bit length must be 64");
        }
        sModulus = MOD64;
    }

    static u64 modulus()
    {
        return sModulus;
    }

    static u64 add(u64 lhs, u64 rhs)
    {
        return static_cast<u64>((static_cast<u128>(lhs) + rhs) % modulus());
    }

    static u64 sub(u64 lhs, u64 rhs)
    {
        return lhs >= rhs ? lhs - rhs : modulus() - (rhs - lhs);
    }

    static u64 mul(u64 lhs, u64 rhs)
    {
        return static_cast<u64>((static_cast<u128>(lhs) * rhs) % modulus());
    }

    static u64 pow(u64 base, u64 exp)
    {
        u64 result = 1;
        while (exp != 0) {
            if ((exp & 1) != 0) {
                result = mul(result, base);
            }
            base = mul(base, base);
            exp >>= 1;
        }
        return result;
    }

    static u64 inv(u64 value)
    {
        if (value == 0) {
            throw std::runtime_error("division by zero in finite field");
        }
        return pow(value, modulus() - 2);
    }

    static u64 div(u64 lhs, u64 rhs)
    {
        return mul(lhs, inv(rhs));
    }

private:
    inline static u64 sModulus = MOD64;
};

} // namespace paperdedup
