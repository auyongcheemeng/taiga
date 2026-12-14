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

#include "track/scanner.h"

#include "base/file.h"
#include "base/log.h"
#include "base/string.h"
#include "media/anime_db.h"
#include "media/anime_util.h"
#include "taiga/settings.h"
#include "track/episode_util.h"
#include "track/recognition.h"
#include "ui/ui.h"

namespace track {

int Scanner::IdentifyDirectory(const std::wstring& name) {
  static track::recognition::ParseOptions parse_options;
  parse_options.parse_path = false;
  parse_options.streaming_media = false;

  if (!Meow.Parse(name, parse_options, episode_)) {
    LOGD(L"Could not parse directory: {}", name);
    return anime::ID_UNKNOWN;
  }

  static track::recognition::MatchOptions match_options;
  match_options.allow_sequels = false;
  match_options.check_airing_date = false;
  match_options.check_anime_type = false;
  match_options.check_episode_number = false;
  match_options.streaming_media = false;

  Meow.Identify(episode_, false, match_options);

  const auto anime_item = anime::db.Find(episode_.anime_id);

  if (anime_item && Meow.IsValidAnimeType(episode_))
    return anime_item->GetId();

  return anime::ID_UNKNOWN;
}

bool Scanner::OnDirectory(const base::FileSearchResult& result) {
  auto it = directory_cache_.find(result.name);
  if (it == directory_cache_.end())
    it = directory_cache_.emplace(result.name,
                                  IdentifyDirectory(result.name)).first;

  if (it->second == anime::ID_UNKNOWN)
    return false;

  const auto anime_item = anime::db.Find(it->second);
  if (!anime_item)
    return false;

  if (anime_item->GetFolder().empty())
    anime_item->SetFolder(AddTrailingSlash(result.root) + result.name);

  if (anime_id_ && anime_id_.value() == anime_item->GetId()) {
    path_found_ = AddTrailingSlash(result.root) + result.name;
    if (options.skip_files)
      return true;
  }

  return false;
}

void Scanner::IdentifyFile(const std::wstring& path, CachedFile& cached) {
  static track::recognition::ParseOptions parse_options;
  parse_options.parse_path = true;
  parse_options.streaming_media = false;

  if (!Meow.Parse(path, parse_options, episode_)) {
    LOGD(L"Could not parse filename: {}", path);
    return;
  }

  static track::recognition::MatchOptions match_options;
  match_options.allow_sequels = true;
  match_options.check_airing_date = true;
  match_options.check_anime_type = true;
  match_options.check_episode_number = true;
  match_options.streaming_media = false;

  Meow.Identify(episode_, false, match_options);

  const auto anime_item = anime::db.Find(episode_.anime_id);

  if (anime_item && Meow.IsValidAnimeType(episode_) &&
      Meow.IsValidFileExtension(episode_)) {
    cached.anime_id = anime_item->GetId();
    cached.lower = anime::GetEpisodeLow(episode_);
    cached.upper = anime::GetEpisodeHigh(episode_);
  }
}

bool Scanner::OnFile(const base::FileSearchResult& result) {
  const auto path = AddTrailingSlash(result.root) + result.name;

  const uint64_t size = (uint64_t{result.data.nFileSizeHigh} << 32) |
                        result.data.nFileSizeLow;
  const uint64_t mtime =
      (uint64_t{result.data.ftLastWriteTime.dwHighDateTime} << 32) |
      result.data.ftLastWriteTime.dwLowDateTime;

  // Recognition is by far the most expensive step, so skip it for files that
  // haven't changed since the last scan (including files that matched nothing).
  auto [it, inserted] = file_cache_.try_emplace(path);
  auto& cached = it->second;
  if (inserted || cached.size != size || cached.mtime != mtime) {
    cached = CachedFile{};
    cached.size = size;
    cached.mtime = mtime;
    IdentifyFile(path, cached);
  }

  if (cached.anime_id == anime::ID_UNKNOWN)
    return false;

  const auto anime_item = anime::db.Find(cached.anime_id);
  if (!anime_item)
    return false;

  const int upper_bound = cached.upper;
  const int lower_bound = cached.lower;

  // Episode counts can change over time, so this is checked on every scan.
  if (!anime::IsValidEpisodeNumber(upper_bound,
                                   anime_item->GetEpisodeCount()) ||
      !anime::IsValidEpisodeNumber(lower_bound,
                                   anime_item->GetEpisodeCount())) {
    LOGD(L"Invalid episode number: {}-{}\nFile: {}",
         lower_bound, upper_bound, path);
    return false;
  }

  for (int i = lower_bound; i <= upper_bound; ++i) {
    anime_item->SetEpisodeAvailability(i, true, path);
  }

  if (anime_id_ && anime_id_.value() == anime_item->GetId()) {
    // Check if we've found the episode we were looking for
    if (episode_number_ > 0 && episode_number_ >= lower_bound &&
        episode_number_ <= upper_bound) {
      path_found_ = path;
      return true;
    }
    // Check if all episodes are available
    if (episode_number_ == 0 && IsAllEpisodesAvailable(*anime_item)) {
      return true;
    }
  }

  return false;
}

void Scanner::ClearCache() {
  file_cache_.clear();
  directory_cache_.clear();
}

void Scanner::ValidateCache() {
  // Title data changed (anime added, titles edited, etc.), so earlier
  // recognition results, including negative ones, may no longer be correct.
  if (cache_generation_ != Meow.titles_generation()) {
    ClearCache();
    cache_generation_ = Meow.titles_generation();
  }
}

bool Scanner::Search(const std::wstring& root) {
  ValidateCache();

  return base::FileSearch::Search(root,
      [this](const base::FileSearchResult& result) {
        return OnDirectory(result);
      },
      [this](const base::FileSearchResult& result) {
        return OnFile(result);
      }
  );
}

const std::wstring& Scanner::path_found() const {
  return path_found_;
}

void Scanner::set_anime_id(int anime_id) {
  if (anime::IsValidId(anime_id)) {
    anime_id_ = anime_id;
  } else {
    anime_id_.reset();
  }
}

void Scanner::set_episode_number(int episode_number) {
  episode_number_ = episode_number;
}

void Scanner::set_path_found(const std::wstring& path_found) {
  path_found_ = path_found;
}

}  // namespace track

////////////////////////////////////////////////////////////////////////////////

void ScanAvailableEpisodes(bool silent) {
  for (auto& [id, item] : anime::db.items) {
    anime::ValidateFolder(item);
  }

  ScanAvailableEpisodes(silent, anime::ID_UNKNOWN, 0);
}

void ScanAvailableEpisodes(bool silent, int anime_id, int episode_number) {
  using track::scanner;

  const auto library_folders = taiga::settings.GetLibraryFolders();

  // Check if any library folder is available
  if (!silent && library_folders.empty()) {
    ui::OnSettingsLibraryFoldersEmpty();
    return;
  }

  if (!silent) {
    ui::taskbar_list.SetProgressState(TBPF_INDETERMINATE);
    ui::SetSharedCursor(IDC_WAIT);
    ui::ChangeStatusText(L"Scanning available episodes...");
  }

  scanner.set_anime_id(anime_id);
  scanner.set_episode_number(episode_number);
  // Casting file size threshold to int shouldn't be a problem, as the value
  // is never supposed to exceed INT_MAX (i.e. ~2GB).
  scanner.options.min_file_size =
      taiga::settings.GetLibraryFileSizeThreshold();
  scanner.set_path_found(L"");

  auto anime_item = anime::db.Find(anime_id);
  bool found = false;

  // Avoid refreshing the UI for every episode; one refresh happens at the end.
  anime::Item::notify_availability_changes = false;

  if (anime_item) {
    // Check if the anime folder still exists
    anime::ValidateFolder(*anime_item);

    // Search the anime folder for available episodes
    if (!anime_item->GetFolder().empty()) {
      scanner.options.skip_directories = true;
      scanner.options.skip_files = false;
      scanner.options.skip_subdirectories = false;
      found = scanner.Search(anime_item->GetFolder());
    }

    // Search the cached episode path
    if (!found && !anime_item->GetNextEpisodePath().empty()) {
      const auto next_episode_path =
          GetPathOnly(anime_item->GetNextEpisodePath());
      if (!IsEqual(next_episode_path, anime_item->GetFolder())) {
        scanner.options.skip_directories = true;
        scanner.options.skip_files = false;
        scanner.options.skip_subdirectories = true;
        found = scanner.Search(next_episode_path);
      }
    }
  }

  if (!found) {
    // Search library folders for available episodes
    for (const auto& folder : library_folders) {
      if (!FolderExists(folder))
        continue;  // Might be a disconnected external drive
      bool skip_directories = false;
      if (anime_item && !anime_item->GetFolder().empty())
        skip_directories = true;
      scanner.options.skip_directories = skip_directories;
      scanner.options.skip_files = false;
      scanner.options.skip_subdirectories = false;
      if (scanner.Search(folder)) {
        found = true;
        break;
      }
    }
  }

  anime::Item::notify_availability_changes = true;
  for (const int id : anime::Item::pending_availability_changes)
    ui::OnEpisodeAvailabilityChange(id);
  anime::Item::pending_availability_changes.clear();

  if (!silent) {
    ui::taskbar_list.SetProgressState(TBPF_NOPROGRESS);
    ui::SetSharedCursor(IDC_ARROW);
    ui::ClearStatusText();
  }

  ui::OnScanAvailableEpisodesFinished();
}

void ScanAvailableEpisodesQuick() {
  ScanAvailableEpisodesQuick(anime::ID_UNKNOWN);
}

void ScanAvailableEpisodesQuick(int anime_id) {
  using track::scanner;

  for (auto it = anime::db.items.rbegin();
       it != anime::db.items.rend(); ++it) {
    anime::Item& anime_item = it->second;

    if (anime_id != anime::ID_UNKNOWN && anime_item.GetId() != anime_id)
      continue;

    const auto folder = anime_item.GetFolder();

    if (folder.empty() || !FolderExists(folder))
      continue;

    scanner.set_anime_id(anime_item.GetId());
    scanner.set_episode_number(0);
    scanner.options.min_file_size =
        taiga::settings.GetLibraryFileSizeThreshold();
    scanner.options.skip_directories = true;
    scanner.options.skip_files = false;
    scanner.options.skip_subdirectories = false;

    scanner.Search(folder);
  }

  ui::OnScanAvailableEpisodesFinished();
}
