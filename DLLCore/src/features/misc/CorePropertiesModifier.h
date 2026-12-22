#pragma once
#include <stddef.h>
#include <stdint.h>
struct ID3D11Device;

namespace CorePropertiesModifier
{
    constexpr uint32_t MaxCores = 64, MaxLevels = 5, Fields = 6, IconSize = 64;

    enum class Status : uint32_t { Waiting, Ready, SignatureMissing, InvalidData, Conflict, Stopped };

    enum class Kind : uint32_t { Scalar, Seconds, Percent, Count, Toggle };

    enum class Action : uint32_t { SetValue, SetEnabled, RestoreCore, RestoreAll };

    struct Property
    {
        const char *label;
        Kind kind;
    };

    struct Row
    {
        uint32_t id{}, type{}, levels{}, enabled{}, changed[MaxLevels]{};
        char key[80]{}, name[128]{}, description[1024]{}, upgrade[512]{};
        float original[MaxLevels][Fields]{}, desired[MaxLevels][Fields]{}, live[MaxLevels][Fields]{};
    };

    struct Snapshot
    {
        uint64_t session{}, heartbeat{};
        uint32_t generation{}, imageRevision{}, count{}, error{}, writes{}, conflicts{};
        Status status = Status::Waiting;
        Row rows[MaxCores]{};
    };

    struct Command
    {
        Action action{};
        uint32_t id{}, field{}, level{}; // level=MaxLevels means every native level
        float value{};
    };

    // The in-game ImGui page reads the backend through this bounded, PID-scoped channel.
    bool ReadSnapshot(Snapshot &out, uint32_t targetPid = 0);

    bool Submit(const Command &command);

    bool CopyIcon(uint32_t id, uint32_t *bgra, size_t pixels);

    void Disconnect();

    Property Describe(uint32_t id, uint32_t field);

    void FormatDescription(const Row &row, uint32_t level, char *out, size_t size);

    bool HasNumericProperties(uint32_t id);

    bool IsRawProperty(uint32_t id, uint32_t field);

    // DLL render-thread lifecycle; no work runs under DllMain.
    void Update();

    bool TryShutdown();

    void OnGraphics(ID3D11Device *device);

    void RenderInternal();
} // namespace CorePropertiesModifier
