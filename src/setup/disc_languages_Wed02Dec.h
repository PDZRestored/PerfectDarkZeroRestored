// The languages on the player's disc (Wed 2 Dec 2026). Read from the game files (the game data root): Rare keeps each
// language's text, speech and lip-sync banks in its own folder under ASSETS\loc (loc\english\..., loc\german\...).
// The game's language is the console language, user_language (1 English, 2 Japanese, 3 German, 4 French, 5 Spanish,
// 6 Italian, 7 Korean, 8 Traditional Chinese, 9 Portuguese, 10 Simplified Chinese, 11 Polish, 12 Russian), read when
// the game starts; a language the disc lacks falls back to English.
#pragma once

#include <filesystem>
#include <string>
#include <vector>

namespace pdz::languages
{
  struct Language
  {
    int id;              // user_language
    const wchar_t *name; // as the settings window shows it
    const char *folder;  // Rare's folder name under loc
  };
  // All twelve console languages, in user_language order.
  const std::vector<Language> &All();
  // The languages whose folder is on the disc (with at least one file in it), in user_language order. Empty when the
  // loc folder was not found (then the settings window lists all twelve).
  std::vector<Language> OnDisc(const std::filesystem::path &game_root);
  // For the log: the loc folder found, every folder in it and its file count / size.
  std::string Describe(const std::filesystem::path &game_root);
  // (Fri 4 Dec) The disc has Latin American Spanish (loc\\latam) and no other Spanish: the US discs. Known once
  // Describe has run (at start, before the game does).
  bool OnlyLatinSpanish();
} // namespace pdz::languages
