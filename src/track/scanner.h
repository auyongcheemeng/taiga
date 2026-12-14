/*
** Taiga
** Copyright (C) 2010-2021, Eren Okka
**
** This program is free software: you can redistribute it and/or modify
** it under the terms of the GNU General Public License as published by
** the Free Software Foundation, either version 3 of the License, or
** (at your option) any later version.
**
** This program is distributed in the hope that it will be useful,
** but WITHOUT ANY WARRANTY; without even the implied warranty of
** MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
** GNU General Public License for more details.
**
** You should have received a copy of the GNU General Public License
** along with this program.  If not, see <http://www.gnu.org/licenses/>.
*/

#pragma once

#include <cstdint>
#include <optional>
#include <string>
#include <unordered_map>

#include "base/file_search.h"
#include "track/episode.h"

namespace track {

class Scanner : public base::FileSearch {
public:
  bool Search(const std::wstring& root);

  const std::wstring& path_found() const;

  void set_anime_id(int anime_id);
  void set_episode_number(int episode_number);
  void set_path_found(const std::wstring& path_found);

  void ClearCache();

private:
  struct CachedFile {
    uint64_t size = 0;
    uint64_t mtime = 0;
    int anime_id = 0;  // anime::ID_UNKNOWN (0) means "no match"
    int lower = 0;
    int upper = 0;
  };

  bool OnDirectory(const base::FileSearchResult& result);
  bool OnFile(const base::FileSearchResult& result);

  int IdentifyDirectory(const std::wstring& name);
  void IdentifyFile(const std::wstring& path, CachedFile& cached);
  void ValidateCache();

  std::unordered_map<std::wstring, CachedFile> file_cache_;  // by full path
  std::unordered_map<std::wstring, int> directory_cache_;    // by folder name
  unsigned cache_generation_ = 0;

  std::optional<int> anime_id_;
  anime::Episode episode_;
  int episode_number_ = 0;
  std::wstring path_found_;
};

inline Scanner scanner;

}  // namespace track

void ScanAvailableEpisodes(bool silent);
void ScanAvailableEpisodes(bool silent, int anime_id, int episode_number);
void ScanAvailableEpisodesQuick();
void ScanAvailableEpisodesQuick(int anime_id);
