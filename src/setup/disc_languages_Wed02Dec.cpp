// The languages on the player's disc (Wed 2 Dec 2026). See disc_languages_Wed02Dec.h.
#include "disc_languages_Wed02Dec.h"

#include <algorithm>
#include <cctype>
#include <system_error>

#include <fmt/format.h>

namespace pdz::languages
{
  namespace
  {
    namespace fs = std::filesystem;
    std::string Lower(std::string s)
    {
      for (char &c : s)
      {
        c = char(std::tolower(static_cast<unsigned char>(c)));
      }
      return s;
    }
    // The loc folder: <root>\ASSETS\loc, searched a few levels down (the dump may keep the disc's PDZ folder).
    fs::path FindLoc(const fs::path &root)
    {
      std::error_code ec;
      if (root.empty() || !fs::is_directory(root, ec))
      {
        return {};
      }
      std::vector<std::pair<fs::path, int>> todo{{root, 0}};
      for (size_t i = 0; i < todo.size() && i < 400; ++i)
      {
        const auto [dir, depth] = todo[i];
        for (fs::directory_iterator it(dir, ec), end; !ec && it != end; it.increment(ec))
        {
          if (!it->is_directory(ec))
          {
            continue;
          }
          const std::string name = Lower(it->path().filename().string());
          if (name == "loc")
          {
            return it->path();
          }
          if (depth < 3 && (name == "assets" || name == "pdz" || depth == 0))
          {
            todo.push_back({it->path(), depth + 1});
          }
        }
      }
      return {};
    }
    // Folder names Rare may use for a language (lower case).
    bool Matches(const std::string &folder, const Language &l)
    {
      if (folder == l.folder)
      {
        return true;
      }
      switch (l.id)
      {
      case 5: return folder == "latam"; // (Fri 4 Dec) the US discs' Latin American Spanish (latam_spanish_Fri04Dec.cpp)
      case 8: return folder == "chinese" || folder == "tchinese" || folder == "cht";
      case 10: return folder == "schinese" || folder == "chs";
      default: return false;
      }
    }
    bool g_only_latam = false; // (Fri 4 Dec) set by Describe at start
    struct Count
    {
      size_t files = 0;
      uintmax_t bytes = 0;
    };
    Count CountFiles(const fs::path &dir)
    {
      Count c;
      std::error_code ec;
      for (fs::recursive_directory_iterator it(dir, ec), end; !ec && it != end && c.files < 200000; it.increment(ec))
      {
        if (it->is_regular_file(ec))
        {
          ++c.files;
          c.bytes += it->file_size(ec);
        }
      }
      return c;
    }
  } // namespace

  const std::vector<Language> &All()
  {
    static const std::vector<Language> all = {
        {1, L"English", "english"},   {2, L"Japanese", "japanese"},           {3, L"Deutsch (German)", "german"},
        {4, L"Français (French)", "french"}, {5, L"Español (Spanish)", "spanish"}, {6, L"Italiano (Italian)", "italian"},
        {7, L"Korean", "korean"},     {8, L"Traditional Chinese", "tchinese"}, {9, L"Português (Portuguese)", "portuguese"},
        {10, L"Simplified Chinese", "schinese"}, {11, L"Polski (Polish)", "polish"}, {12, L"Russian", "russian"}};
    return all;
  }

  std::vector<Language> OnDisc(const fs::path &game_root)
  {
    std::vector<Language> out;
    const fs::path loc = FindLoc(game_root);
    if (loc.empty())
    {
      return out;
    }
    std::error_code ec;
    std::vector<std::string> folders;
    for (fs::directory_iterator it(loc, ec), end; !ec && it != end; it.increment(ec))
    {
      if (it->is_directory(ec) && !fs::is_empty(it->path(), ec))
      {
        folders.push_back(Lower(it->path().filename().string()));
      }
    }
    for (const Language &l : All())
    {
      if (std::any_of(folders.begin(), folders.end(), [&](const std::string &f) { return Matches(f, l); }))
      {
        out.push_back(l);
        if (l.id == 5 && std::find(folders.begin(), folders.end(), l.folder) == folders.end())
        {
          out.back().name = L"Espa\u00F1ol (Latin American Spanish)"; // (Fri 4 Dec) a US disc
        }
      }
    }
    return out;
  }

  bool OnlyLatinSpanish() { return g_only_latam; }

  std::string Describe(const fs::path &game_root)
  {
    const fs::path loc = FindLoc(game_root);
    if (loc.empty())
    {
      return "no loc folder found under the game files: the settings window lists all twelve languages";
    }
    std::string s = "the disc's language folders:";
    std::error_code ec;
    bool latam = false, spanish = false;
    for (fs::directory_iterator it(loc, ec), end; !ec && it != end; it.increment(ec))
    {
      if (it->is_directory(ec) && !fs::is_empty(it->path(), ec))
      {
        const std::string f = Lower(it->path().filename().string());
        latam |= f == "latam";
        spanish |= f == "spanish";
      }
    }
    g_only_latam = latam && !spanish;
    for (fs::directory_iterator it(loc, ec), end; !ec && it != end; it.increment(ec))
    {
      if (it->is_directory(ec))
      {
        const Count c = CountFiles(it->path());
        const std::string name = Lower(it->path().filename().string());
        const auto &all = All();
        const auto known = std::find_if(all.begin(), all.end(), [&](const Language &l) { return Matches(name, l); });
        s += fmt::format(" {} ({} files, {:.1f} MB{})", it->path().filename().string(), c.files, double(c.bytes) / 1048576.0,
                         known == all.end() ? ", not a console language" : fmt::format(", user_language {}", known->id));
      }
    }
    return s;
  }
} // namespace pdz::languages
