// Places downloads can go. Internal storage is always listed; cards and USB
// drives come from the mount table. A card is known by a marker file in its
// downloads folder, so it keeps its identity when it mounts somewhere else,
// and a card that is not in the mount table is absent even if its old
// mount folder is still there (writing there would fill internal storage).
#pragma once

#include <cstdint>
#include <string>
#include <vector>

#include "media/model.h"

namespace mt::media {

// Where the mount table and free space come from. Tests feed fake ones.
class VolumeSource {
 public:
  virtual ~VolumeSource() = default;
  virtual std::string mounts() = 0;  // /proc/mounts format
  virtual bool space(const std::string& path, int64_t& total, int64_t& free) = 0;
};

// /proc/mounts and statvfs. MANATEE_MOUNTS names another file to read
// instead (testing).
class SystemVolumes : public VolumeSource {
 public:
  std::string mounts() override;
  bool space(const std::string& path, int64_t& total, int64_t& free) override;
};

struct MountEntry {
  std::string device, path, fstype;
};
// Parses /proc/mounts text, undoing the octal escapes (\040 for a space).
std::vector<MountEntry> parseMounts(const std::string& text);

class VolumeList {
 public:
  static constexpr const char* kInternal = "internal";
  static constexpr const char* kFolder = "manatee";              // on a card
  static constexpr const char* kMarker = ".manatee-volume";
  // The same under the app's old name. A card's old folder is renamed when
  // it is first seen; if that fails it stays in use, and an old marker is
  // read as well as a new one, so a card keeps its id and its downloads.
  static constexpr const char* kOldFolder = "matinee";
  static constexpr const char* kOldMarker = ".matinee-volume";

  // `internalRoot`: the downloads folder on internal storage.
  VolumeList(VolumeSource* source, std::string internalRoot);

  // Mount points under these count as removable. Default: /run/media/,
  // /media/, /mnt/ (MANATEE_REMOVABLE_PREFIX adds one).
  std::vector<std::string> removablePrefixes;

  // Internal storage first, then every removable mount, with free space.
  std::vector<Volume> list();
  // The volume with this id if it is mounted now.
  bool find(const std::string& id, Volume& out);
  // Makes the downloads folder and marker so the volume can take
  // downloads. A card without a marker gets a new id. False if the folder
  // cannot be written.
  bool prepare(Volume& v);
  // Free space where `path` lives.
  bool space(const std::string& path, int64_t& total, int64_t& free) { return source_->space(path, total, free); }

 private:
  bool removable(const MountEntry& m) const;
  std::string cardFolder(const std::string& mountPath);
  Volume internal();

  VolumeSource* source_;
  std::string internalRoot_;
};

}  // namespace mt::media
