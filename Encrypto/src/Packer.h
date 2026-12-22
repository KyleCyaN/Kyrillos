#pragma once
#include <string>
#include <vector>

namespace Encrypto
{
    class Packer
    {
    public:
        struct InputFile
        {
            std::string name;
            std::vector<uint8_t> data;
        };

        struct Config
        {
            std::string stubPath;
            std::string outputPath;
            std::vector<InputFile> files;
        };

        static bool Pack(const Config &cfg);

    private:
        Packer() = delete;
    };
} // namespace Encrypto
