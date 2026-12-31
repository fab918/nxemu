#include "companion_screen.h"
#include "core/core.h"
#include "core/hle/kernel/k_process.h"
#include "core/memory.h"
#include "os_settings.h"
#include <3rd_party/peanuts_rt/upstream/peanuts/rt/peanuts_rt.h>
#include <algorithm>
#include <cctype>
#include <chrono>
#include <common/dynamic_library.h>
#include <common/hex_util.h>
#include <common/thread.h>
#include <fstream>
#include <module_common/log.h>
#include <string>
#include <vector>
#include <yuzu_common/fs/filesystem_interfaces.h>
#include <yuzu_common/fs/path_util.h>

namespace
{
// The page size packages are made for: the AYN Thor's bottom screen, Peanuts Native's default
constexpr uint32_t kDefaultPanelWidth = 1240;
constexpr uint32_t kDefaultPanelHeight = 1080;

enum class CompanionMode : int32_t
{
    Auto = 0,   // when the frontend reports a second screen (a dual-screen handheld)
    Always = 1, // also without one: a window on desktop, to try a package
    Off = 2,
};

// The game's RomFS (with its LayeredFS mods) for "romfs:" assets. The backing files are not safe to read from
// two threads at once, and the runtime's asset workers may: every call takes the lock.
class RomFs
{
public:
    explicit RomFs(IVirtualDirectoryPtr root) :
        m_root(std::move(root))
    {
    }

    PnRtRomfs Callbacks()
    {
        PnRtRomfs romfs{};
        romfs.user = this;
        romfs.open = [](void * user, const char * path, uint64_t * size) { return static_cast<RomFs *>(user)->Open(path, size); };
        romfs.read = [](void * user, int handle, uint64_t offset, void * buffer, uint64_t length) { return static_cast<RomFs *>(user)->Read(handle, offset, buffer, length); };
        romfs.close = [](void * user, int handle) { static_cast<RomFs *>(user)->Close(handle); };
        romfs.list = [](void * user, const char * path, void (*cb)(void *, const char *, int), void * cbUser) { return static_cast<RomFs *>(user)->List(path, cb, cbUser); };
        return romfs;
    }

private:
    int Open(const char * path, uint64_t * size)
    {
        std::scoped_lock lock{m_mutex};
        IVirtualFilePtr file(m_root->GetFileRelative(path));
        if (!file)
        {
            return -1;
        }
        *size = file->GetSize();
        const auto slot = std::find_if(m_files.begin(), m_files.end(), [](const IVirtualFilePtr & entry) { return !entry; });
        if (slot != m_files.end())
        {
            *slot = std::move(file);
            return static_cast<int>(slot - m_files.begin());
        }
        m_files.push_back(std::move(file));
        return static_cast<int>(m_files.size() - 1);
    }

    int64_t Read(int handle, uint64_t offset, void * buffer, uint64_t length)
    {
        std::scoped_lock lock{m_mutex};
        if (handle < 0 || static_cast<size_t>(handle) >= m_files.size() || !m_files[handle])
        {
            return -1;
        }
        return static_cast<int64_t>(m_files[handle]->ReadBytes(static_cast<uint8_t *>(buffer), length, offset));
    }

    void Close(int handle)
    {
        std::scoped_lock lock{m_mutex};
        if (handle >= 0 && static_cast<size_t>(handle) < m_files.size())
        {
            m_files[handle] = IVirtualFilePtr{};
        }
    }

    int List(const char * path, void (*cb)(void *, const char *, int), void * cbUser)
    {
        std::scoped_lock lock{m_mutex};
        IVirtualDirectoryPtr dir(path[0] == '\0' ? m_root->Duplicate() : m_root->GetDirectoryRelative(path));
        if (!dir)
        {
            return 0;
        }
        if (cb != nullptr)
        {
            IVirtualDirectoryListPtr dirs(dir->GetSubdirectories());
            for (uint32_t i = 0, n = dirs ? dirs->GetSize() : 0; i < n; ++i)
            {
                IVirtualDirectoryPtr entry(dirs->GetItem(i));
                cb(cbUser, entry->GetName(), 1);
            }
            IVirtualFileListPtr files(dir->GetFiles());
            for (uint32_t i = 0, n = files ? files->GetSize() : 0; i < n; ++i)
            {
                IVirtualFilePtr entry(files->GetItem(i));
                cb(cbUser, entry->GetName(), 0);
            }
        }
        return 1;
    }

    IVirtualDirectoryPtr m_root;
    std::vector<IVirtualFilePtr> m_files;
    std::mutex m_mutex;
};

// The package installed for the title: a folder of the package root whose dualscreen/manifest.json names it.
// As in Peanuts Native, a dot folder and a ".new" / ".old" left by an interrupted install are passed over.
std::optional<std::filesystem::path> FindPackage(uint64_t titleId)
{
    std::error_code ec;
    const std::string want = fmt::format("{:016X}", titleId);
    for (const std::filesystem::directory_entry & entry : std::filesystem::directory_iterator(CompanionScreen::PackageRoot(), ec))
    {
        const std::string name = entry.path().filename().string();
        if (!entry.is_directory(ec) || name.starts_with('.') || name.ends_with(".new") || name.ends_with(".old"))
        {
            continue;
        }
        std::ifstream manifest(entry.path() / "dualscreen" / "manifest.json");
        std::string head(4096, '\0');
        manifest.read(head.data(), static_cast<std::streamsize>(head.size()));
        head.resize(static_cast<size_t>(manifest.gcount()));
        const size_t key = head.find("\"title_id\"");
        const size_t quote = key != std::string::npos ? head.find('"', key + 10) : std::string::npos;
        if (quote == std::string::npos || head.size() < quote + 17)
        {
            continue;
        }
        std::string title = head.substr(quote + 1, 16);
        std::transform(title.begin(), title.end(), title.begin(), [](unsigned char c) { return static_cast<char>(std::toupper(c)); });
        if (title == want)
        {
            return entry.path();
        }
    }
    return std::nullopt;
}

void RuntimeLog(int level, const char * where, const char * message)
{
    switch (level)
    {
    case 0:
    case 1: LOG_DEBUG(Core, "Companion: {}: {}", where, message); break;
    case 2: LOG_INFO(Core, "Companion: {}: {}", where, message); break;
    case 3: LOG_WARNING(Core, "Companion: {}: {}", where, message); break;
    default: LOG_ERROR(Core, "Companion: {}: {}", where, message); break;
    }
}
} // namespace

// The library, its entry points and one runtime instance.
class CompanionRuntime
{
public:
#define COMPANION_FUNCTIONS(X)  \
    X(pn_rt_create)             \
    X(pn_rt_destroy)            \
    X(pn_rt_tick)               \
    X(pn_rt_frame)              \
    X(pn_rt_touch)              \
    X(pn_rt_set_panel)          \
    X(pn_rt_set_present)        \
    X(pn_rt_lifecycle)
#define COMPANION_DECLARE(name) decltype(&::name) name{};
    COMPANION_FUNCTIONS(COMPANION_DECLARE)
#undef COMPANION_DECLARE

    bool Load()
    {
        // Among the app's libraries on Android, in the bundle's Frameworks on macOS, beside the executable elsewhere
        const std::string name = DynamicLibrary::GetFilename("nxemu-companion");
#if defined(__ANDROID__)
        const std::string & file = name;
#elif defined(__APPLE__)
        const std::string file = Common::FS::PathToUTF8String(Common::FS::GetExeDirectory().parent_path() / "Frameworks" / name);
#else
        const std::string file = Common::FS::PathToUTF8String(Common::FS::GetExeDirectory() / name);
#endif
        if (!m_library.Open(file.c_str()))
        {
            LOG_WARNING(Core, "Companion: {} could not be loaded", file);
            return false;
        }
#define COMPANION_RESOLVE(name)                       \
        if (!m_library.GetSymbol(#name, &name))       \
        {                                             \
            LOG_WARNING(Core, "Companion: {} has no {}", file, #name); \
            return false;                             \
        }
        COMPANION_FUNCTIONS(COMPANION_RESOLVE)
#undef COMPANION_RESOLVE
        return true;
    }

    ~CompanionRuntime()
    {
        if (rt != nullptr)
        {
            pn_rt_destroy(rt);
        }
    }

    PnRt * rt{};
    Kernel::KProcess * process{};
    std::unique_ptr<RomFs> romfs;

private:
    DynamicLibrary m_library;
};

CompanionScreen::CompanionScreen(Core::System & system, IOperatingSystem & os) :
    m_system(system),
    m_os(os),
    m_panelWidth(kDefaultPanelWidth),
    m_panelHeight(kDefaultPanelHeight)
{
}

CompanionScreen::~CompanionScreen()
{
    m_onShutdown.reset();
    Stop();
}

std::filesystem::path CompanionScreen::PackageRoot()
{
    return Common::FS::GetYuzuPath(Common::FS::YuzuPath::YuzuDir) / "companions";
}

void CompanionScreen::SetMainModule(const uint8_t buildId[32], uint64_t mainAddress, uint64_t mainSize)
{
    std::copy_n(buildId, m_buildId.size(), m_buildId.begin());
    m_mainAddress = mainAddress;
    m_mainSize = mainSize;
}

void CompanionScreen::Start()
{
    Stop();
    {
        std::scoped_lock lock{m_wakeMutex};
        m_shown = true; // as a new runtime starts
    }
    const CompanionMode mode = static_cast<CompanionMode>(osSettings.companion_screen);
    if (mode == CompanionMode::Off || (mode == CompanionMode::Auto && !osSettings.companion_screen_available))
    {
        return;
    }
    Kernel::KProcess * const process = m_system.ApplicationProcess();
    if (process == nullptr || m_mainAddress == 0)
    {
        return;
    }
    const uint64_t titleId = process->GetProgramId();
    const std::optional<std::filesystem::path> package = FindPackage(titleId);
    if (!package)
    {
        LOG_INFO(Core, "Companion: no package for {:016X} in {}", titleId, PackageRoot().string());
        m_state = CompanionState::NoPackage;
        return;
    }

    auto runtime = std::make_unique<CompanionRuntime>();
    if (!runtime->Load())
    {
        m_state = CompanionState::Unavailable;
        return;
    }
    runtime->process = process;

    RomFsControllerPtr romfsController;
    uint64_t programId = 0;
    SaveDataFactoryPtr saveData;
    if (m_system.GetSystemloader().FileSystemController().OpenProcess(&programId, saveData.GetAddressForSet(), romfsController.GetAddressForSet(), process->GetProcessId()) && romfsController)
    {
        IVirtualFilePtr romfsFile(romfsController->OpenRomFSCurrentProcess());
        IVirtualDirectoryPtr romfsDir(romfsFile ? romfsFile->ExtractRomFS() : nullptr);
        if (romfsDir)
        {
            runtime->romfs = std::make_unique<RomFs>(std::move(romfsDir));
        }
    }

    const std::string packageDir = package->string();
    const std::string dataDir = (PackageRoot() / ".runtime").string();
    const std::string buildId = Common::HexToString(m_buildId);

    PnRtConfig config{};
    config.package_dir = packageDir.c_str();
    config.data_dir = dataDir.c_str();
    config.title_id = titleId;
    config.build_id_hex = buildId.c_str();
    config.main_base = m_mainAddress;
    config.main_size = m_mainSize;
    config.panel_w = m_panelWidth;
    config.panel_h = m_panelHeight;
    config.language = 1 + static_cast<int>(osSettings.language_index);
    config.log = RuntimeLog;
    config.log_level = 2;
    if (runtime->romfs)
    {
        config.romfs = runtime->romfs->Callbacks();
    }
    config.memory.user = process;
    config.memory.read = [](void * user, uint64_t address, void * buffer, size_t length) -> int {
        Core::Memory::Memory & memory = static_cast<Kernel::KProcess *>(user)->GetCoreMemory();
        return memory.IsValidVirtualAddressRange(address, length) && memory.ReadBlockUnsafe(address, buffer, length) ? 1 : 0;
    };
    config.memory.write = [](void * user, uint64_t address, const void * buffer, size_t length) -> int {
        Core::Memory::Memory & memory = static_cast<Kernel::KProcess *>(user)->GetCoreMemory();
        return memory.IsValidVirtualAddressRange(address, length) && memory.WriteBlock(address, buffer, length) ? 1 : 0;
    };
    config.memory.heap_range = [](void * user, uint64_t * base, uint64_t * openLength) {
        const Kernel::KProcessPageTable & table = static_cast<Kernel::KProcess *>(user)->GetKPageTable();
        *base = table.GetHeapRegionStart().GetValue();
        *openLength = table.GetNormalMemorySize();
    };
    // No code access (config.helper) and no stop of the game's threads (config.guest): a package's load plans
    // and patches are refused, and so are writes that need the game stopped. Reads and plain writes work.

    runtime->rt = runtime->pn_rt_create(&config);
    if (runtime->rt == nullptr)
    {
        LOG_WARNING(Core, "Companion: the package in {} was refused", packageDir);
        m_state = CompanionState::Refused;
        return;
    }
    LOG_INFO(Core, "Companion: {} runs for {:016X}", packageDir, titleId);
    {
        std::unique_lock lock{m_mutex};
        m_runtime = std::move(runtime);
    }
    m_state = CompanionState::Running;
    m_thread = std::jthread([this](std::stop_token stop) { Run(stop); });
    // The process goes away with the shutdown: the runtime stops before, it reads the process's memory
    m_onShutdown.emplace(m_system.GetShutdownToken(), std::function<void()>([this] { Stop(); }));
}

void CompanionScreen::Stop()
{
    if (m_thread.joinable())
    {
        m_thread.request_stop();
        m_thread.join();
    }
    std::unique_ptr<CompanionRuntime> runtime;
    {
        std::unique_lock lock{m_mutex};
        runtime = std::move(m_runtime);
    }
    runtime.reset();
    m_state = CompanionState::Off;
}

// The runtime counts in ticks of a 60th of a second, so it ticks at that rate whatever the game's frame rate,
// and not while the game is paused (Eden Duo's timing event stops then too). While the page is hidden (its window
// closed) the thread sleeps until it is shown again: a closed companion costs nothing.
void CompanionScreen::Run(std::stop_token stop)
{
    Common::SetCurrentThreadName("Companion");
    const std::chrono::nanoseconds period{1000000000 / PN_RT_TICK_HZ};
    std::chrono::steady_clock::time_point next = std::chrono::steady_clock::now();
    bool paused = false;
    while (!stop.stop_requested())
    {
        {
            std::unique_lock lock{m_wakeMutex};
            if (!m_shown)
            {
                m_wake.wait(lock, stop, [this] { return m_shown; });
                next = std::chrono::steady_clock::now();
                continue;
            }
        }
        const bool nowPaused = m_os.IsEmulationPaused();
        if (nowPaused != paused)
        {
            m_runtime->pn_rt_lifecycle(m_runtime->rt, nowPaused ? 1 : 0);
            paused = nowPaused;
        }
        if (!paused)
        {
            m_runtime->pn_rt_tick(m_runtime->rt);
        }
        next += period;
        const std::chrono::steady_clock::time_point now = std::chrono::steady_clock::now();
        if (next < now)
        {
            next = now; // late (a breakpoint, a stall): no burst of ticks to catch up
        }
        std::unique_lock lock{m_wakeMutex};
        m_wake.wait_until(lock, stop, next, [this] { return !m_shown; });
    }
}

CompanionState CompanionScreen::State() const
{
    return m_state;
}

bool CompanionScreen::Frame(uint32_t & width, uint32_t & height, uint32_t * pixels, uint32_t pixelCapacity)
{
    // A new frame that does not fit still reports its size and stays new: the caller grows its buffer and asks again
    std::shared_lock lock{m_mutex};
    width = height = 0;
    return m_runtime && m_runtime->pn_rt_frame(m_runtime->rt, &width, &height, pixels, pixelCapacity) != 0 && pixels != nullptr;
}

void CompanionScreen::Touch(uint32_t finger, float x, float y, bool down)
{
    std::shared_lock lock{m_mutex};
    if (m_runtime)
    {
        const float panelX = std::clamp(x, 0.0f, 1.0f) * static_cast<float>(m_panelWidth - 1);
        const float panelY = std::clamp(y, 0.0f, 1.0f) * static_cast<float>(m_panelHeight - 1);
        m_runtime->pn_rt_touch(m_runtime->rt, finger, static_cast<uint32_t>(panelX + 0.5f), static_cast<uint32_t>(panelY + 0.5f), down ? 1 : 0);
    }
}

void CompanionScreen::SetPanelSize(uint32_t width, uint32_t height)
{
    if (width == 0 || height == 0)
    {
        return;
    }
    m_panelWidth = width;
    m_panelHeight = height;
    std::shared_lock lock{m_mutex};
    if (m_runtime)
    {
        m_runtime->pn_rt_set_panel(m_runtime->rt, width, height);
    }
}

void CompanionScreen::SetShown(bool shown)
{
    {
        std::shared_lock lock{m_mutex};
        if (m_runtime)
        {
            m_runtime->pn_rt_set_present(m_runtime->rt, shown ? 1 : 0);
        }
    }
    {
        std::scoped_lock lock{m_wakeMutex};
        m_shown = shown;
    }
    m_wake.notify_all();
}
