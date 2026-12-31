// Native renderer, path tracing: the disk cache of its compiled programs and pipelines, and their background
// compile (native_pt_shader_cache_Tue15Dec.h; Tue 15 Dec 2026, item 6).
#include "native_pt_shader_cache_Tue15Dec.h"

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#include <dxgi1_4.h> // the adapter and driver a saved pipeline belongs to

#include <algorithm>
#include <atomic>
#include <chrono>
#include <condition_variable>
#include <cstring>
#include <deque>
#include <filesystem>
#include <fstream>
#include <memory>
#include <mutex>
#include <thread>
#include <unordered_map>

#include <fmt/format.h>
#include <rex/cvar.h>
#include <rex/hash.h> // XXH3_64bits
#include <rex/logging.h>

#include "native_depth20e4.h" // the compiler (DXC), IsSignedDxil
#include "native_dxc.h"       // NativeCacheDir

REXCVAR_DEFINE_BOOL(pdz_pt_shader_cache_Tue15Dec, true, "Render",
                    "Full path tracing (Tue 15 Dec): its compiled programs and pipelines are kept on disk "
                    "(<native cache>\\pt_shaders) and fetched in the background while the menus show, instead of 72 s of "
                    "compiling at the first frame of a level at every launch. A changed shader, another compiler, GPU or "
                    "driver is noticed by itself (another key: made again). False = compiled at first use, as before. "
                    "Logged: 'pdz_pt_cache: ...'.");
REXCVAR_DEFINE_BOOL(pdz_pt_shader_cache_pso_Tue15Dec, true, "Render",
                    "(testing; a part of pdz_pt_shader_cache_Tue15Dec, which must be on) the driver's pipelines for the path "
                    "tracer's passes are kept on disk too and handed back at the next launch. False = only the compiled "
                    "programs are kept; the driver makes every pipeline again at each launch (about 8 s, as before).");
REXCVAR_DEFINE_BOOL(pdz_pt_programs_shipped_Fri18Dec, true, "Render",
                    "Full path tracing (Fri 18 Dec, start-up): a program that is not in the player's own cache is read from "
                    "the build's own pre-compiled programs (<exe folder>\\pt_programs, made at BUILD time by "
                    "pdz_pt_programs_make_Fri18Dec; the same key: the program's text, the compile arguments, the compiler), so "
                    "no player compiles them (58 s on f38's first launch). False = the player's cache only, as before.");
REXCVAR_DEFINE_STRING(pdz_pt_programs_make_Fri18Dec, "", "Render",
                      "(BUILD step, not for play; with pdz_pt_full_Thu03Dec=true) a folder: every path-tracing program is "
                      "compiled into it and the game then ends at once, before its window. The release ships that folder as "
                      "<exe folder>\\pt_programs.");
REXCVAR_DEFINE_STRING(pdz_test_pt_pipelines_dir_Thu31Dec, "", "Render",
                      "(testing, Thu 31 Dec: measuring a real first start) a folder: path tracing's saved programs and pipelines are "
                      "kept in it instead of the player's own (an empty folder = nothing saved helps, and the player's own stay as "
                      "they are). Empty = the player's own folder, as always.");
REXCVAR_DEFINE_INT32(pdz_pt_shader_cache_test_Tue15Dec, 0, "Render",
                     "(testing, pdz_pt_shader_cache_Tue15Dec) not 0: a comment line with this number is added to the text "
                     "of every path-tracing program, so each is 'a changed shader': the first launch with a new number "
                     "must compile them all again, the second must read them from disk.");

namespace pdz::native::ptcache
{
  namespace
  {
    namespace fs = std::filesystem;
    constexpr uint32_t kFormat = 1;                  // the two file layouts below
    constexpr uint64_t kMaxFileBytes = 64ull << 20;  // one file (a program is 0.1 to 1 MB, a pipeline a few MB)
    constexpr uint64_t kMaxDirBytes = 256ull << 20;  // the folder: the oldest files go above it
    constexpr auto kMaxAge = std::chrono::hours(24 * 30);

    struct DxilHeader
    {
      char magic[8]; // "PDZPTDX1"
      uint32_t format;
      uint32_t source_size;
      uint64_t source_check; // a second hash of the text (the file's name is the first)
      uint64_t payload_size;
      uint64_t payload_hash;
    };
    static_assert(sizeof(DxilHeader) == 40);
    struct PsoHeader
    {
      char magic[8]; // "PDZPTPS1"
      uint32_t format;
      uint32_t vendor, device, subsys, revision;
      uint32_t reserved;
      uint64_t driver;
      uint64_t payload_size;
      uint64_t payload_hash; // (a damaged blob is not handed to the driver)
    };
    static_assert(sizeof(PsoHeader) == 56);

    const std::string &Dir()
    {
      // (Fri 18 Dec, item A) the build step writes into its own folder
      static const std::string dir =
          !REXCVAR_GET(pdz_pt_programs_make_Fri18Dec).empty()        ? std::string(REXCVAR_GET(pdz_pt_programs_make_Fri18Dec))
          : !REXCVAR_GET(pdz_test_pt_pipelines_dir_Thu31Dec).empty() ? std::string(REXCVAR_GET(pdz_test_pt_pipelines_dir_Thu31Dec)) // (Thu 31 Dec, measuring)
                                                                     : NativeCacheDir() + "\\pt_shaders";
      return dir;
    }
    // (Fri 18 Dec, item A: pdz_pt_programs_shipped_Fri18Dec) the build's own pre-compiled programs; read only, never written or tidied
    const std::string &ShippedDir()
    {
      static const std::string dir = ExeDir() + "\\pt_programs";
      return dir;
    }
    std::atomic<uint32_t> g_from_shipped{0};
    std::mutex g_noted_mutex;
    std::vector<uint64_t> g_noted;
    bool g_noted_read = false;

    // The whole file, or false (missing, unreadable, empty, too large).
    bool ReadWhole(const std::string &path, std::vector<uint8_t> &out)
    {
      out.clear();
      std::ifstream f(path, std::ios::binary | std::ios::ate);
      if (!f)
      {
        return false;
      }
      const std::streamoff size = f.tellg();
      if (size <= 0 || uint64_t(size) > kMaxFileBytes)
      {
        return false;
      }
      out.resize(size_t(size));
      f.seekg(0);
      f.read(reinterpret_cast<char *>(out.data()), size);
      if (!f || f.gcount() != size)
      {
        out.clear();
        return false;
      }
      return true;
    }

    // Under a temporary name, then renamed: a reader (or a crash) never meets half a file.
    bool WriteAtomic(const std::string &path, const void *head, size_t head_size, const void *body, size_t body_size)
    {
      std::error_code ec;
      fs::create_directories(Dir(), ec);
      const std::string tmp = fmt::format("{}.{}.tmp", path, GetCurrentThreadId());
      {
        std::ofstream f(tmp, std::ios::binary | std::ios::trunc);
        if (!f)
        {
          return false;
        }
        f.write(static_cast<const char *>(head), std::streamsize(head_size));
        f.write(static_cast<const char *>(body), std::streamsize(body_size));
        f.flush();
        if (!f)
        {
          f.close();
          DeleteFileA(tmp.c_str());
          return false;
        }
      }
      if (!MoveFileExA(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING))
      {
        DeleteFileA(tmp.c_str());
        return false;
      }
      return true;
    }

    // A file that was used: its time is moved up (at most once a day), so the clean-up's "not used for 30 days" holds.
    void Touch(const std::string &path)
    {
      std::error_code ec;
      const auto now = fs::file_time_type::clock::now();
      const auto t = fs::last_write_time(path, ec);
      if (!ec && now - t > std::chrono::hours(24))
      {
        fs::last_write_time(path, now, ec);
      }
    }

    // ---------------------------------------------------------------- programs (DXIL)
    struct Key
    {
      uint64_t name = 0, check = 0;
      uint32_t size = 0;
    };
    Key KeyOf(const std::string &source)
    {
      // What the DXIL depends on besides the text: the arguments and the compiler DLLs
      static const uint64_t id = [] {
        const std::string s = depth20e4::CompileIdentity() + fmt::format(" | cache format {}", kFormat);
        return XXH3_64bits(s.data(), s.size());
      }();
      Key k;
      k.name = XXH3_64bits_withSeed(source.data(), source.size(), id);
      k.check = XXH3_64bits_withSeed(source.data(), source.size(), id ^ 0x9E3779B97F4A7C15ull);
      k.size = uint32_t(source.size());
      return k;
    }
    std::string DxilPath(const Key &k) { return fmt::format("{}\\{:016x}.dxil", Dir(), k.name); }

    bool LoadDxilAt(const std::string &path, const Key &k, std::vector<uint8_t> &out, bool touch);
    bool LoadDxil(const Key &k, std::vector<uint8_t> &out)
    {
      if (LoadDxilAt(DxilPath(k), k, out, true))
      {
        return true;
      }
      if (REXCVAR_GET(pdz_pt_programs_shipped_Fri18Dec) && REXCVAR_GET(pdz_pt_programs_make_Fri18Dec).empty() &&
          LoadDxilAt(fmt::format("{}\\{:016x}.dxil", ShippedDir(), k.name), k, out, false))
      {
        ++g_from_shipped;
        return true;
      }
      return false;
    }
    bool LoadDxilAt(const std::string &path, const Key &k, std::vector<uint8_t> &out, bool touch)
    {
      std::vector<uint8_t> file;
      if (!ReadWhole(path, file) || file.size() <= sizeof(DxilHeader))
      {
        out.clear();
        return false;
      }
      DxilHeader h;
      std::memcpy(&h, file.data(), sizeof(h));
      const size_t payload = file.size() - sizeof(h);
      if (std::memcmp(h.magic, "PDZPTDX1", 8) != 0 || h.format != kFormat || h.source_size != k.size || h.source_check != k.check ||
          h.payload_size != payload || h.payload_hash != XXH3_64bits(file.data() + sizeof(h), payload))
      {
        out.clear();
        return false; // (another layout, another text under the same name, short or damaged: made again and written over)
      }
      out.assign(file.begin() + sizeof(h), file.end());
      if (!depth20e4::IsSignedDxil(out))
      {
        out.clear();
        return false;
      }
      if (touch)
      {
        Touch(path);
      }
      return true;
    }

    bool SaveDxil(const Key &k, const std::vector<uint8_t> &dxil)
    {
      DxilHeader h{};
      std::memcpy(h.magic, "PDZPTDX1", 8);
      h.format = kFormat;
      h.source_size = k.size;
      h.source_check = k.check;
      h.payload_size = dxil.size();
      h.payload_hash = XXH3_64bits(dxil.data(), dxil.size());
      return WriteAtomic(DxilPath(k), &h, sizeof(h), dxil.data(), dxil.size());
    }

    std::string Salted(const std::string &source, int32_t salt)
    {
      return source + fmt::format("\n// pdz_pt_shader_cache_test_Tue15Dec {}\n", salt);
    }

    struct Job
    {
      std::string source;
      const char *what = "";
      Key key;
      std::vector<uint8_t> dxil;
      int state = 0; // 0 queued, 1 on a worker, 2 done, 3 failed (the pass compiles it itself and logs why)
      DWORD worker = 0; // state 1: the thread that has it (a pass that waits for it lifts that thread's priority)
      bool from_disk = false;
    };
    struct State
    {
      std::mutex mutex;
      std::condition_variable done;
      std::unordered_map<uint64_t, std::shared_ptr<Job>> jobs; // by key.name; a job leaves when a pass takes it
      std::deque<uint64_t> queue;
      bool started = false;
      bool urgent = false; // a pass has had to wait or compile: the level is waiting, the workers go to normal priority
      uint32_t threads = 0, workers = 0, listed = 0;
      std::chrono::steady_clock::time_point t0;
      // the background's work
      uint32_t bg_disk = 0, bg_compiled = 0, bg_failed = 0;
      double bg_compile_ms = 0.0, bg_wall_ms = -1.0;
      // what the passes took
      uint32_t took_bg_disk = 0, took_bg_compiled = 0, took_waited = 0, took_inline = 0, own_disk = 0, own_compiled = 0, unlisted = 0;
      double waited_ms = 0.0, own_compile_ms = 0.0;
      // pipelines
      uint32_t pso_disk = 0, pso_made = 0, pso_refused = 0;
      double pso_disk_ms = 0.0, pso_made_ms = 0.0;
    };
    // (never destroyed: the workers are detached and a pass may ask at exit)
    State &S()
    {
      static State *s = new State();
      return *s;
    }

    // Files not used for 30 days go; above the folder's limit the oldest go; a temporary file left by a crash goes.
    // Only this folder, only these three kinds of file.
    void CleanUp()
    {
      struct File
      {
        fs::path path;
        uint64_t size;
        fs::file_time_type time;
      };
      std::vector<File> files;
      uint64_t total = 0;
      uint32_t removed = 0;
      std::error_code ec;
      const auto now = fs::file_time_type::clock::now();
      fs::directory_iterator it(Dir(), ec);
      const fs::directory_iterator end;
      for (; !ec && it != end; it.increment(ec))
      {
        std::error_code e2;
        if (!it->is_regular_file(e2) || e2)
        {
          continue;
        }
        const std::string ext = it->path().extension().string();
        if (ext != ".dxil" && ext != ".pso" && ext != ".tmp")
        {
          continue;
        }
        const uint64_t size = it->file_size(e2);
        const auto time = e2 ? fs::file_time_type{} : it->last_write_time(e2);
        if (e2)
        {
          continue;
        }
        if (ext == ".tmp" ? now - time > std::chrono::hours(1) : now - time > kMaxAge)
        {
          removed += fs::remove(it->path(), e2) ? 1 : 0;
          continue;
        }
        if (ext != ".tmp")
        {
          files.push_back({it->path(), size, time});
          total += size;
        }
      }
      if (total > kMaxDirBytes)
      {
        std::sort(files.begin(), files.end(), [](const File &a, const File &b) { return a.time < b.time; });
        for (const File &f : files)
        {
          if (total <= kMaxDirBytes * 3 / 4)
          {
            break;
          }
          std::error_code e2;
          if (fs::remove(f.path, e2))
          {
            total -= std::min(total, f.size);
            ++removed;
          }
        }
      }
      if (removed)
      {
        REXLOG_INFO("pdz_pt_cache: clean-up: {} old files removed from {} ({} MB kept)", removed, Dir(), total >> 20);
      }
    }

    void Worker()
    {
      SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_BELOW_NORMAL);
      State &s = S();
      for (;;)
      {
        std::shared_ptr<Job> job;
        {
          std::unique_lock<std::mutex> lock(s.mutex);
          while (!job && !s.queue.empty())
          {
            const uint64_t name = s.queue.front();
            s.queue.pop_front();
            auto it = s.jobs.find(name);
            if (it != s.jobs.end() && it->second->state == 0) // (else a pass took it meanwhile)
            {
              job = it->second;
              job->state = 1;
              job->worker = GetCurrentThreadId();
              if (s.urgent)
              {
                SetThreadPriority(GetCurrentThread(), THREAD_PRIORITY_NORMAL);
              }
            }
          }
          if (!job)
          {
            // nothing left for this worker; the last one out writes the line and tidies the folder
            const bool last = --s.workers == 0;
            if (!last)
            {
              return;
            }
            s.bg_wall_ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - s.t0).count();
            REXLOG_INFO("pdz_pt_cache: background done: {} programs listed, {} read from disk, {} compiled ({} failed) on {} threads; "
                        "{:.1f} s from the start of the work, {:.1f} s of compiling in all; {} taken by a pass before their turn; "
                        "{} of those read came from the build's own pre-compiled programs ({})",
                        s.listed, s.bg_disk, s.bg_compiled, s.bg_failed, s.threads, s.bg_wall_ms / 1000.0, s.bg_compile_ms / 1000.0,
                        s.took_inline, g_from_shipped.load(), ShippedDir());
            lock.unlock();
            CleanUp();
            return;
          }
        }
        std::vector<uint8_t> out;
        std::string errors;
        const bool disk = LoadDxil(job->key, out);
        bool ok = disk;
        double ms = 0.0;
        if (!disk)
        {
          const auto t0 = std::chrono::steady_clock::now();
          ok = depth20e4::CompileStandalone(job->source, out, errors) && !out.empty();
          ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
          const bool saved = ok && SaveDxil(job->key, out);
          REXLOG_INFO("pdz_pt_cache: '{}' {} in the background in {:.0f} ms ({} KB of text, {} KB compiled{}{})", job->what,
                      ok ? "compiled" : "did NOT compile", ms, job->source.size() / 1024, out.size() / 1024,
                      ok && !saved ? "; NOT saved: the folder cannot be written" : "",
                      ok ? std::string() : "; its pass compiles it again at first use and logs why: " + errors.substr(0, 200));
        }
        {
          std::lock_guard<std::mutex> lock(s.mutex);
          s.bg_compile_ms += ms;
          if (ok)
          {
            job->dxil = std::move(out);
            job->from_disk = disk;
            job->state = 2;
            ++(disk ? s.bg_disk : s.bg_compiled);
          }
          else
          {
            job->state = 3;
            ++s.bg_failed;
          }
          std::string().swap(job->source);
        }
        s.done.notify_all();
      }
    }

    // ---------------------------------------------------------------- pipelines
    struct AdapterId
    {
      uint32_t vendor = 0, device = 0, subsys = 0, revision = 0;
      uint64_t driver = 0; // user-mode driver version (IDXGIAdapter::CheckInterfaceSupport)
      bool known = false;
    };
    // (as native_pipeline.cpp's QueryAdapter: the pipeline library's own rule)
    const AdapterId &Adapter(ID3D12Device *device)
    {
      static std::once_flag once;
      static AdapterId id;
      std::call_once(once, [device] {
        HMODULE dxgi = GetModuleHandleW(L"dxgi.dll"); // loaded by the provider (the swap chain)
        using PFN_CreateFactory = HRESULT(WINAPI *)(REFIID, void **);
        const auto create = dxgi ? reinterpret_cast<PFN_CreateFactory>(reinterpret_cast<void *>(GetProcAddress(dxgi, "CreateDXGIFactory1")))
                                 : nullptr;
        IDXGIFactory4 *factory = nullptr;
        if (!create || FAILED(create(IID_PPV_ARGS(&factory))) || !factory)
        {
          return;
        }
        IDXGIAdapter1 *adapter = nullptr;
        if (SUCCEEDED(factory->EnumAdapterByLuid(device->GetAdapterLuid(), IID_PPV_ARGS(&adapter))) && adapter)
        {
          DXGI_ADAPTER_DESC1 desc = {};
          LARGE_INTEGER umd = {};
          if (SUCCEEDED(adapter->GetDesc1(&desc)) && SUCCEEDED(adapter->CheckInterfaceSupport(__uuidof(IDXGIDevice), &umd)))
          {
            id.vendor = desc.VendorId;
            id.device = desc.DeviceId;
            id.subsys = desc.SubSysId;
            id.revision = desc.Revision;
            id.driver = uint64_t(umd.QuadPart);
            id.known = true;
          }
          adapter->Release();
        }
        factory->Release();
      });
      return id;
    }

    ID3D12PipelineState *MakePlain(ID3D12Device *device, const D3D12_GRAPHICS_PIPELINE_STATE_DESC &d)
    {
      ID3D12PipelineState *pso = nullptr;
      return SUCCEEDED(device->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&pso))) ? pso : nullptr;
    }
  } // namespace

  bool On() { return REXCVAR_GET(pdz_pt_shader_cache_Tue15Dec); }

  uint64_t Hash(const void *data, size_t size) { return XXH3_64bits(data, size); }

  void Prewarm(std::vector<Source> list)
  {
    if (!On() || list.empty())
    {
      return;
    }
    State &s = S();
    {
      std::lock_guard<std::mutex> lock(s.mutex);
      if (s.started)
      {
        return;
      }
      s.started = true;
      s.t0 = std::chrono::steady_clock::now();
    }
    const int32_t salt = REXCVAR_GET(pdz_pt_shader_cache_test_Tue15Dec);
    // The longest text first (the longest compile), so the last worker does not end alone on a big one.
    std::sort(list.begin(), list.end(), [](const Source &a, const Source &b) { return a.source.size() > b.source.size(); });
    std::vector<std::shared_ptr<Job>> jobs;
    for (Source &e : list)
    {
      auto job = std::make_shared<Job>();
      job->source = salt ? Salted(e.source, salt) : std::move(e.source);
      job->what = e.what;
      job->key = KeyOf(job->source);
      jobs.push_back(std::move(job));
    }
    uint32_t threads = 0, listed = 0;
    {
      std::lock_guard<std::mutex> lock(s.mutex);
      for (std::shared_ptr<Job> &job : jobs)
      {
        const uint64_t name = job->key.name;
        if (s.jobs.emplace(name, std::move(job)).second)
        {
          s.queue.push_back(name);
          ++s.listed;
        }
      }
      // A quarter of the logical processors, 1 to 4, below normal priority (as the renderer's other compile workers):
      // the game keeps its cores
      s.threads = std::min<uint32_t>(std::clamp(std::thread::hardware_concurrency() / 4, 1u, 4u), std::max<uint32_t>(s.listed, 1u));
      s.workers = s.threads;
      threads = s.threads;
      listed = s.listed;
    }
    REXLOG_INFO("pdz_pt_cache: {} path-tracing programs wanted: read from {} or compiled, in the background on {} threads "
                "(pdz_pt_shader_cache_Tue15Dec{})",
                listed, Dir(), threads, salt ? fmt::format("; testing: text changed by number {}", salt) : std::string());
    for (uint32_t t = 0; t < threads; ++t)
    {
      std::thread(Worker).detach();
    }
  }

  // (Fri 18 Dec, item A) for the loading bar: how many of the listed programs are there
  void Progress(uint32_t &done, uint32_t &listed)
  {
    State &s = S();
    std::lock_guard<std::mutex> lock(s.mutex);
    listed = s.listed;
    done = s.bg_disk + s.bg_compiled + s.bg_failed + s.took_inline;
  }
  bool MakeMode() { return !REXCVAR_GET(pdz_pt_programs_make_Fri18Dec).empty(); }

  // (Fri 18 Dec, item A) every pipeline a pass has ever asked for on this PC (its key: pass, targets, program) is noted in
  // <cache>\pso_list.txt, so the next start makes them all behind the loading bar and none at its first use
  namespace
  {
    void NotedRead()
    {
      if (g_noted_read)
      {
        return;
      }
      g_noted_read = true;
      std::ifstream f(Dir() + "\\pso_list.txt");
      std::string line;
      while (f && std::getline(f, line) && g_noted.size() < 512)
      {
        char *end = nullptr;
        const uint64_t key = std::strtoull(line.c_str(), &end, 16);
        if (end != line.c_str() && key && std::find(g_noted.begin(), g_noted.end(), key) == g_noted.end())
        {
          g_noted.push_back(key);
        }
      }
    }
  } // namespace
  void NotePso(uint64_t key)
  {
    if (!On() || !key)
    {
      return;
    }
    std::lock_guard<std::mutex> lock(g_noted_mutex);
    NotedRead();
    if (std::find(g_noted.begin(), g_noted.end(), key) != g_noted.end() || g_noted.size() >= 512)
    {
      return;
    }
    g_noted.push_back(key);
    std::error_code ec;
    fs::create_directories(Dir(), ec);
    std::ofstream f(Dir() + "\\pso_list.txt", std::ios::app);
    if (f)
    {
      f << fmt::format("{:016x}\n", key);
    }
  }
  std::vector<uint64_t> NotedPsos()
  {
    std::lock_guard<std::mutex> lock(g_noted_mutex);
    NotedRead();
    return g_noted;
  }

  bool WaitBackground(double max_s)
  {
    State &s = S();
    const auto t0 = std::chrono::steady_clock::now();
    for (;;)
    {
      {
        std::lock_guard<std::mutex> lock(s.mutex);
        if (!s.started || s.bg_wall_ms >= 0.0)
        {
          return true;
        }
      }
      if (std::chrono::duration<double>(std::chrono::steady_clock::now() - t0).count() > max_s)
      {
        return false;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    }
  }

  bool Dxil(const std::string &source_in, std::vector<uint8_t> &out, const char *what, std::string &errors)
  {
    out.clear();
    // (the pipeline list's collecting passes hand out placeholders, not DXIL: never cached. They do not run while a level
    // draws, where the path tracer's passes compile; this is belt and braces)
    if (!On() || depth20e4::batch::Collecting())
    {
      return depth20e4::CompilePixelShader(source_in, out, errors) && !out.empty();
    }
    const int32_t salt = REXCVAR_GET(pdz_pt_shader_cache_test_Tue15Dec);
    std::string salted;
    if (salt)
    {
      salted = Salted(source_in, salt);
    }
    const std::string &source = salt ? salted : source_in;
    const Key key = KeyOf(source);
    State &s = S();
    bool unlisted = false;
    {
      std::unique_lock<std::mutex> lock(s.mutex);
      auto it = s.jobs.find(key.name);
      if (it != s.jobs.end())
      {
        const std::shared_ptr<Job> job = it->second;
        bool waited = false;
        // The level waits from here on: what the workers still have to do is done at normal priority (below normal, a
        // busy processor could keep the render thread waiting longer than its own compile took before the cache)
        if (job->state != 2 && !s.urgent)
        {
          s.urgent = true; // (the workers' next programs: Worker)
          for (const auto &running : s.jobs) // (the ones they have now; a worker cannot end while this thread holds the lock)
          {
            if (running.second->state != 1)
            {
              continue;
            }
            if (HANDLE th = OpenThread(THREAD_SET_INFORMATION, FALSE, running.second->worker))
            {
              SetThreadPriority(th, THREAD_PRIORITY_NORMAL);
              CloseHandle(th);
            }
          }
        }
        if (job->state == 1)
        {
          // a worker is compiling it now: its end is sooner than a second compile from the start
          // (never for ever: after 5 minutes this thread compiles it itself, as before the cache)
          const auto t0 = std::chrono::steady_clock::now();
          const bool ended = s.done.wait_for(lock, std::chrono::minutes(5), [&] { return job->state >= 2; });
          const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
          s.waited_ms += ms;
          ++s.took_waited;
          waited = true;
          REXLOG_INFO("pdz_pt_cache: '{}' was still compiling in the background: waited {:.0f} ms{}", what, ms,
                      ended ? "" : " and gave up: compiled here");
        }
        const int state = job->state;
        s.jobs.erase(key.name); // (a queued one: the worker skips it; this thread makes it now, as before the cache)
        if (state == 2 && job->key.check == key.check && job->key.size == key.size && !job->dxil.empty())
        {
          out = std::move(job->dxil);
          if (!waited)
          {
            ++(job->from_disk ? s.took_bg_disk : s.took_bg_compiled);
          }
          return true;
        }
        if (state == 0)
        {
          ++s.took_inline;
        }
      }
      else if (s.started)
      {
        ++s.unlisted;
        unlisted = true;
      }
    }
    if (LoadDxil(key, out))
    {
      std::lock_guard<std::mutex> lock(s.mutex);
      ++s.own_disk;
      return true;
    }
    const auto t0 = std::chrono::steady_clock::now();
    if (!depth20e4::CompilePixelShader(source, out, errors) || out.empty())
    {
      out.clear();
      return false;
    }
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    const bool saved = SaveDxil(key, out);
    {
      std::lock_guard<std::mutex> lock(s.mutex);
      ++s.own_compiled;
      s.own_compile_ms += ms;
    }
    REXLOG_INFO("pdz_pt_cache: '{}' compiled at its first use in {:.0f} ms ({} KB of text, {} KB compiled{}{})", what, ms, source.size() / 1024,
                out.size() / 1024, saved ? "" : "; NOT saved: the folder cannot be written",
                unlisted ? "; it is not in the background list (fxrt::PrewarmShaders)" : "");
    return true;
  }

  ID3D12PipelineState *MakePso(ID3D12Device *device, D3D12_GRAPHICS_PIPELINE_STATE_DESC &d, uint64_t root_id, uint32_t pass)
  {
    if (!On() || !REXCVAR_GET(pdz_pt_shader_cache_pso_Tue15Dec) || !root_id || !d.VS.pShaderBytecode || !d.PS.pShaderBytecode)
    {
      return MakePlain(device, d);
    }
    const AdapterId &a = Adapter(device);
    if (!a.known)
    {
      return MakePlain(device, d); // (the GPU or driver cannot be named: nothing is kept)
    }
    // Everything PsoMake puts into the description, the programs and root signature by their bytes, and whose pipeline it is
    std::string ident = fmt::format("pso {} | vs {:016x} {} | ps {:016x} {} | root {:016x} | rt {}", kFormat,
                                    XXH3_64bits(d.VS.pShaderBytecode, d.VS.BytecodeLength), d.VS.BytecodeLength,
                                    XXH3_64bits(d.PS.pShaderBytecode, d.PS.BytecodeLength), d.PS.BytecodeLength, root_id, d.NumRenderTargets);
    for (uint32_t i = 0; i < 8; ++i)
    {
      ident += fmt::format(" {}", uint32_t(d.RTVFormats[i]));
    }
    ident += fmt::format(" | ds {} {} {} {} | blend {} {} | raster {} {} {} | topo {} | samples {} mask {:x} | gpu {:04x} {:04x} {:08x} {} driver {:016x}",
                         uint32_t(d.DSVFormat), d.DepthStencilState.DepthEnable, uint32_t(d.DepthStencilState.DepthWriteMask),
                         uint32_t(d.DepthStencilState.DepthFunc), d.BlendState.RenderTarget[0].BlendEnable,
                         uint32_t(d.BlendState.RenderTarget[0].RenderTargetWriteMask), uint32_t(d.RasterizerState.FillMode),
                         uint32_t(d.RasterizerState.CullMode), d.RasterizerState.DepthClipEnable, uint32_t(d.PrimitiveTopologyType),
                         d.SampleDesc.Count, d.SampleMask, a.vendor, a.device, a.subsys, a.revision, a.driver);
    const std::string path = fmt::format("{}\\{:016x}.pso", Dir(), XXH3_64bits(ident.data(), ident.size()));
    State &s = S();
    HRESULT refused = S_OK;
    std::vector<uint8_t> file;
    if (ReadWhole(path, file) && file.size() > sizeof(PsoHeader))
    {
      PsoHeader h;
      std::memcpy(&h, file.data(), sizeof(h));
      const size_t payload = file.size() - sizeof(h);
      if (std::memcmp(h.magic, "PDZPTPS1", 8) == 0 && h.format == kFormat && h.vendor == a.vendor && h.device == a.device &&
          h.subsys == a.subsys && h.revision == a.revision && h.driver == a.driver && h.payload_size == payload &&
          h.payload_hash == XXH3_64bits(file.data() + sizeof(h), payload))
      {
        const auto t0 = std::chrono::steady_clock::now();
        d.CachedPSO.pCachedBlob = file.data() + sizeof(h);
        d.CachedPSO.CachedBlobSizeInBytes = payload;
        ID3D12PipelineState *pso = nullptr;
        const HRESULT hr = device->CreateGraphicsPipelineState(&d, IID_PPV_ARGS(&pso));
        d.CachedPSO.pCachedBlob = nullptr;
        d.CachedPSO.CachedBlobSizeInBytes = 0;
        const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
        if (SUCCEEDED(hr) && pso)
        {
          {
            std::lock_guard<std::mutex> lock(s.mutex);
            ++s.pso_disk;
            s.pso_disk_ms += ms;
          }
          Touch(path);
          REXLOG_INFO("pdz_pt_cache: pipeline of pass {} (target {} mask {}) from the disk cache in {:.0f} ms ({} KB)", pass, uint32_t(d.RTVFormats[0]), uint32_t(d.DSVFormat), ms, payload / 1024);
          return pso;
        }
        // (D3D12_ERROR_DRIVER_VERSION_MISMATCH, D3D12_ERROR_ADAPTER_NOT_FOUND, E_INVALIDARG: not this driver's, or not this
        // description's: made again below and written over)
        refused = hr;
      }
    }
    const auto t0 = std::chrono::steady_clock::now();
    ID3D12PipelineState *pso = MakePlain(device, d);
    const double ms = std::chrono::duration<double, std::milli>(std::chrono::steady_clock::now() - t0).count();
    if (!pso)
    {
      return nullptr;
    }
    size_t kb = 0;
    bool saved = false;
    ID3DBlob *blob = nullptr;
    if (SUCCEEDED(pso->GetCachedBlob(&blob)) && blob && blob->GetBufferSize() > 0 && blob->GetBufferSize() < kMaxFileBytes)
    {
      PsoHeader h{};
      std::memcpy(h.magic, "PDZPTPS1", 8);
      h.format = kFormat;
      h.vendor = a.vendor;
      h.device = a.device;
      h.subsys = a.subsys;
      h.revision = a.revision;
      h.driver = a.driver;
      h.payload_size = blob->GetBufferSize();
      h.payload_hash = XXH3_64bits(blob->GetBufferPointer(), blob->GetBufferSize());
      kb = blob->GetBufferSize() / 1024;
      saved = WriteAtomic(path, &h, sizeof(h), blob->GetBufferPointer(), blob->GetBufferSize());
    }
    if (blob)
    {
      blob->Release();
    }
    {
      std::lock_guard<std::mutex> lock(s.mutex);
      ++s.pso_made;
      s.pso_made_ms += ms;
      s.pso_refused += FAILED(refused) ? 1 : 0;
    }
    REXLOG_INFO("pdz_pt_cache: pipeline of pass {} (target {} mask {}) made by the driver in {:.0f} ms ({}{})", pass, uint32_t(d.RTVFormats[0]), uint32_t(d.DSVFormat), ms,
                saved ? fmt::format("saved, {} KB", kb) : std::string("NOT saved"),
                FAILED(refused) ? fmt::format("; the saved one was refused: {:#x}", uint32_t(refused)) : std::string());
    return pso;
  }

  void LogSummary(const char *group)
  {
    if (!On())
    {
      return;
    }
    State &s = S();
    std::lock_guard<std::mutex> lock(s.mutex);
    const uint32_t disk = s.took_bg_disk + s.own_disk, compiled = s.took_bg_compiled + s.took_waited + s.own_compiled;
    REXLOG_INFO("pdz_pt_cache: summary at '{} ready': {} programs from the disk cache, {} compiled this launch ({} in the background "
                "before they were needed, {} waited for {:.1f} s, {} at first use {:.1f} s); pipelines so far: {} from the disk cache "
                "({:.0f} ms), {} made by the driver ({:.0f} ms)",
                group, disk, compiled, s.took_bg_compiled, s.took_waited, s.waited_ms / 1000.0, s.own_compiled, s.own_compile_ms / 1000.0,
                s.pso_disk, s.pso_disk_ms, s.pso_made, s.pso_made_ms);
  }
} // namespace pdz::native::ptcache
