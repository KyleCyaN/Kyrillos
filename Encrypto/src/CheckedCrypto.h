#pragma once
#include "Encrypto.h"

namespace Encrypto
{
    struct SecretVectorScope
    {
        std::vector<uint8_t> &bytes;

        explicit SecretVectorScope(std::vector<uint8_t> &v) : bytes(v)
        {
        }

        ~SecretVectorScope()
        {
            if (!bytes.empty())SecureZero(bytes.data(), bytes.size());
        }

        SecretVectorScope(const SecretVectorScope &) = delete;

        SecretVectorScope &operator=(const SecretVectorScope &) = delete;
    };

    struct SecretScope
    {
        void *data;
        size_t size;

        ~SecretScope()
        {
            if (data) SecureZero(data, size);
        }

        SecretScope(const SecretScope &) = delete;

        SecretScope &operator=(const SecretScope &) = delete;

        SecretScope(void *p, size_t n) : data(p), size(n)
        {
        }
    };
} // namespace Encrypto
