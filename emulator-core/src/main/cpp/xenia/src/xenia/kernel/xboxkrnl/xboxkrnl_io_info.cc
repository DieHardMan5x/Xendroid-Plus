/**
 ******************************************************************************
 * Xenia : Xbox 360 Emulator Research Project                                 *
 ******************************************************************************
 * Copyright 2022 Ben Vanik. All rights reserved.                             *
 * Released under the BSD license - see LICENSE in the root for more details. *
 ******************************************************************************
 */

#include <atomic>
#include <cstring>
#include <mutex>
#include <string>
#include <unordered_map>

#include "xenia/base/filesystem.h"
#include "xenia/base/logging.h"
#include "xenia/base/math.h"
#include "xenia/kernel/info/file.h"
#include "xenia/kernel/info/volume.h"
#include "xenia/kernel/kernel_state.h"
#include "xenia/kernel/util/shim_utils.h"
#include "xenia/kernel/xboxkrnl/xboxkrnl_io_helpers.h"
#include "xenia/kernel/xboxkrnl/xboxkrnl_ob.h"
#include "xenia/kernel/xboxkrnl/xboxkrnl_private.h"
#include "xenia/kernel/xfile.h"
#include "xenia/vfs/device.h"
#include "xenia/xbox.h"

namespace xe {
namespace kernel {
namespace xboxkrnl {

namespace {

struct XctdCacheEntry {
  uint64_t size = 0;
  uint64_t write_timestamp = 0;
  bool is_xctd = false;
};

bool QueryFileXctdCompressionCached(XFile* file, vfs::Entry* entry) {
  if (!file || !entry) {
    return false;
  }
  if ((entry->attributes() & vfs::kFileAttributeDirectory) != 0 ||
      entry->size() < sizeof(io_helpers::kXctdMagic)) {
    return false;
  }
  static std::mutex cache_mutex;
  static std::unordered_map<std::string, XctdCacheEntry> cache;

  const std::string& abs_path = entry->absolute_path();
  const uint64_t size = entry->size();
  const uint64_t write_ts = entry->write_timestamp();
  {
    std::lock_guard<std::mutex> lock(cache_mutex);
    auto it = cache.find(abs_path);
    if (it != cache.end() && it->second.size == size &&
        it->second.write_timestamp == write_ts) {
      return it->second.is_xctd;
    }
  }

  bool is_xctd = false;
  vfs::File* vfs_file = file->file();
  const bool has_read_access =
      vfs_file &&
      ((vfs_file->file_access() &
        (vfs::FileAccess::kGenericRead | vfs::FileAccess::kFileReadData)) != 0);
  if (!io_helpers::ShouldQueryAndCacheXctdHeader(has_read_access, false, size)) {
    return false;
  }
  uint8_t header[4] = {};
  size_t bytes_read = 0;
  X_STATUS read_status = X_STATUS_UNSUCCESSFUL;
  kernel_state()->RunBlockingIo(
      [&]() {
        read_status = vfs_file->ReadSync(
            std::span<uint8_t>(header, sizeof(header)), 0, &bytes_read);
      },
      GuestScheduler::BlockingCallClass::kConcurrent);
  if (!XSUCCEEDED(read_status)) {
    return false;
  }
  is_xctd = io_helpers::IsXctdCompressionHeader(header, bytes_read);

  {
    std::lock_guard<std::mutex> lock(cache_mutex);
    if (cache.size() >= 512) {
      cache.clear();
    }
    cache[abs_path] = XctdCacheEntry{size, write_ts, is_xctd};
  }
  return is_xctd;
}

bool IsDevicePrefixedGuestPath(std::string_view path) {
  return xe::utf8::starts_with_case(path, "\\Device\\");
}

}  // namespace

uint32_t GetQueryFileInfoMinimumLength(uint32_t info_class) {
  switch (info_class) {
    case XFileInternalInformation:
      return sizeof(X_FILE_INTERNAL_INFORMATION);
    case XFilePositionInformation:
      return sizeof(X_FILE_POSITION_INFORMATION);
    case XFileXctdCompressionInformation:
      return sizeof(X_FILE_XCTD_COMPRESSION_INFORMATION);
    case XFileNetworkOpenInformation:
      return sizeof(X_FILE_NETWORK_OPEN_INFORMATION);
    // TODO(gibbed): structures to get the size of.
    case XFileModeInformation:
    case XFileAlignmentInformation:
    case XFileSectorInformation:
    case XFileIoPriorityInformation:
      return 4;
    case XFileNameInformation:
    case XFileAllocationInformation:
      return 8;
    case XFileBasicInformation:
      return 40;
    default:
      return 0;
  }
}

dword_result_t NtQueryInformationFile_entry(
    dword_t file_handle, pointer_t<X_IO_STATUS_BLOCK> io_status_block_ptr,
    lpvoid_t info_ptr, dword_t info_length, dword_t info_class) {
  uint32_t minimum_length = GetQueryFileInfoMinimumLength(info_class);
  if (!minimum_length) {
    return X_STATUS_INVALID_INFO_CLASS;
  }

  if (info_length < minimum_length) {
    return X_STATUS_INFO_LENGTH_MISMATCH;
  }

  auto file = kernel_state()->object_table()->LookupObject<XFile>(file_handle);
  if (!file) {
    return X_STATUS_INVALID_HANDLE;
  }

  info_ptr.Zero(info_length);

  X_STATUS status = X_STATUS_SUCCESS;
  uint32_t out_length;

  switch (info_class) {
    case XFileInternalInformation: {
      // Internal unique file pointer. Not sure why anyone would want this.
      // TODO(benvanik): use pointer to fs::entry?
      auto info = info_ptr.as<X_FILE_INTERNAL_INFORMATION*>();
      info->index_number = xe::memory::hash_combine(0, file->path());
      out_length = sizeof(*info);
      break;
    }
    case XFilePositionInformation: {
      auto info = info_ptr.as<X_FILE_POSITION_INFORMATION*>();
      info->current_byte_offset = file->position();
      out_length = sizeof(*info);
      break;
    }
    case XFileAlignmentInformation: {
      // Requested by XMountUtilityDrive XAM-task
      auto info = info_ptr.as<uint32_t*>();
      *info = 0;  // FILE_BYTE_ALIGNMENT?
      out_length = sizeof(*info);
      break;
    }
    case XFileSectorInformation: {
      // SW that uses this seems to use the output as a way of uniquely
      // identifying a file for sorting/lookup so we can just give it an
      // arbitrary 4 byte integer most of the time
      static std::atomic<bool> logged_sector_info_stub{false};
      if (!logged_sector_info_stub.exchange(true, std::memory_order_relaxed)) {
        XELOGW("Stub XFileSectorInformation! (further calls suppressed)");
      }
      auto info = info_ptr.as<uint32_t*>();
      size_t fname_hash = xe::memory::hash_combine(82589933LL, file->path());
      *info = static_cast<uint32_t>(fname_hash ^ (fname_hash >> 32));
      out_length = sizeof(uint32_t);
      break;
    }
    case XFileXctdCompressionInformation: {
      auto entry = file->entry();
      if (!entry) {
        status = X_STATUS_FILE_CLOSED;
        out_length = 0;
        break;
      }
      auto info = info_ptr.as<X_FILE_XCTD_COMPRESSION_INFORMATION*>();
      const bool is_xctd = QueryFileXctdCompressionCached(file.get(), entry);
      info->unknown = is_xctd ? 1u : 0u;
      out_length = sizeof(*info);
      status = X_STATUS_SUCCESS;
      break;
    };
    case XFileNetworkOpenInformation: {
      auto entry = file->entry();
      if (!entry) {
        status = X_STATUS_FILE_CLOSED;
        out_length = 0;
        break;
      }
      // Make sure we're working with up-to-date information, just in case the
      // file size has changed via something other than NtSetInfoFile
      // (eg. seems NtWriteFile might extend the file in some cases). The host
      // lookup can block on a slow drive.
      kernel_state()->RunBlockingIo(
          [&]() { entry->update(); },
          GuestScheduler::BlockingCallClass::kConcurrent);

      auto info = info_ptr.as<X_FILE_NETWORK_OPEN_INFORMATION*>();
      info->creation_time = entry->create_timestamp();
      info->last_access_time = entry->access_timestamp();
      info->last_write_time = entry->write_timestamp();
      info->change_time = entry->write_timestamp();
      info->allocation_size = entry->allocation_size();
      info->end_of_file = entry->size();
      info->attributes = entry->attributes();
      out_length = sizeof(*info);
      break;
    }
    case XFileBasicInformation:
      // The file system takes it to set but not to query.
      status = X_STATUS_INVALID_PARAMETER;
      out_length = 0;
      break;
    default: {
      // Unsupported, for now.
      assert_always();
      status = X_STATUS_INVALID_PARAMETER;
      out_length = 0;
      break;
    }
  }

  // A failed request leaves the status block alone.
  if (io_status_block_ptr && XSUCCEEDED(status)) {
    io_status_block_ptr->status = status;
    io_status_block_ptr->information = out_length;
  }

  return status;
}
DECLARE_XBOXKRNL_EXPORT1(NtQueryInformationFile, kFileSystem, kImplemented);

uint32_t GetSetFileInfoMinimumLength(uint32_t info_class) {
  switch (info_class) {
    case XFileRenameInformation:
      return sizeof(X_FILE_RENAME_INFORMATION);
    case XFileDispositionInformation:
      return sizeof(X_FILE_DISPOSITION_INFORMATION);
    case XFilePositionInformation:
      return sizeof(X_FILE_POSITION_INFORMATION);
    case XFileCompletionInformation:
      return sizeof(X_FILE_COMPLETION_INFORMATION);
    case XFileAllocationInformation:
      return sizeof(X_FILE_ALLOCATION_INFORMATION);
    case XFileEndOfFileInformation:
      return sizeof(X_FILE_END_OF_FILE_INFORMATION);
    // TODO(gibbed): structures to get the size of.
    case XFileModeInformation:
    case XFileIoPriorityInformation:
      return 4;
    case XFileMountPartitionInformation:
      return 8;
    case XFileLinkInformation:
      return 16;
    case XFileBasicInformation:
      return 40;
    case XFileMountPartitionsInformation:
      return 152;
    default:
      return 0;
  }
}

dword_result_t NtSetInformationFile_entry(
    dword_t file_handle, pointer_t<X_IO_STATUS_BLOCK> io_status_block,
    lpvoid_t info_ptr, dword_t info_length, dword_t info_class) {
  uint32_t minimum_length = GetSetFileInfoMinimumLength(info_class);
  if (!minimum_length) {
    return X_STATUS_INVALID_INFO_CLASS;
  }

  if (info_length < minimum_length) {
    return X_STATUS_INFO_LENGTH_MISMATCH;
  }

  auto file = kernel_state()->object_table()->LookupObject<XFile>(file_handle);
  if (!file) {
    return X_STATUS_INVALID_HANDLE;
  }

  X_STATUS result = X_STATUS_SUCCESS;

  switch (info_class) {
    case XFileBasicInformation: {
      auto entry = file->entry();
      if (!entry) {
        result = X_STATUS_FILE_CLOSED;
        break;
      }
      auto info = info_ptr.as<X_FILE_BASIC_INFORMATION*>();
      // Of the attributes only the directory bit is kept, which a file can't
      // take.
      if ((info->attributes & vfs::kFileAttributeDirectory) &&
          !(entry->attributes() & vfs::kFileAttributeDirectory)) {
        result = X_STATUS_INVALID_PARAMETER;
        break;
      }

      // The host calls can block on a slow drive.
      bool basic_result = true;
      kernel_state()->RunBlockingIo(
          [&]() {
            if (info->creation_time) {
              basic_result &= entry->SetCreateTimestamp(info->creation_time);
            }

            if (info->last_access_time) {
              basic_result &=
                  entry->SetAccessTimestamp(info->last_access_time);
            }

            if (info->last_write_time) {
              basic_result &= entry->SetWriteTimestamp(info->last_write_time);
            }
          },
          GuestScheduler::BlockingCallClass::kConcurrent);
      if (!basic_result) {
        result = X_STATUS_UNSUCCESSFUL;
      }

      break;
    }
    case XFileRenameInformation: {
      auto info = info_ptr.as<X_FILE_RENAME_INFORMATION*>();
      // Compute path, possibly attrs relative.
      auto target_name =
          util::TranslateAnsiPath(kernel_memory(), &info->ansi_string);
      xeObStripDosDevicesPrefix(target_name);
      std::filesystem::path target_path = target_name;

      // Place IsValidPath in path from where it can be accessed everywhere
      if (!IsValidPath(xe::path_to_utf8(target_path), false)) {
        return X_STATUS_OBJECT_NAME_INVALID;
      }

      // Use guest backslash semantics (portable on Android POSIX where '\\' is
      // not a host separator for std::filesystem::path::has_filename()).
      if (io_helpers::FindGuestPathLeaf(target_name).empty()) {
        return X_STATUS_INVALID_PARAMETER;
      }

      const bool replace_existing = info->replace_existing != 0;
      auto file_entry = file->entry();
      if (!file_entry) {
        return X_STATUS_FILE_CLOSED;
      }

      // As in IoCreateFile, 0 and 0xFFFFFFFD (ObDosDevices) are not directory
      // handles: the name is a full path (Mass Effect renames its save temp
      // files with 0xFFFFFFFD here).
      if (info->root_dir_handle != 0 && info->root_dir_handle != 0xFFFFFFFD) {
        auto root_file = kernel_state()->object_table()->LookupObject<XFile>(
            info->root_dir_handle);
        if (!root_file) {
          return X_STATUS_INVALID_HANDLE;
        }
        if (target_name.find(':') == std::string::npos &&
            !IsDevicePrefixedGuestPath(target_name)) {
          auto root_entry = root_file->entry();
          if (!root_entry) {
            return X_STATUS_FILE_CLOSED;
          }
          const io_helpers::RenameRelativeParts parts =
              io_helpers::SplitRenameRelativeGuestPath(target_name);
          vfs::Entry* new_parent =
              parts.base.empty() ? root_entry
                                 : root_entry->ResolvePath(parts.base);
          result = file->Rename(new_parent, parts.leaf, replace_existing);
          if (XFAILED(result)) {
            XELOGW(
                "NtSetInformationFile(XFileRenameInformation) failed: "
                "src='{}' dst='{}' (root_dir) replace={} status=0x{:08X}",
                file->path(), target_name, replace_existing,
                static_cast<uint32_t>(result));
          }
          break;
        }
      }

      // Resolve device-relative paths without a drive prefix (e.g.
      // "\autosave\asq_foo.sav" or "autosave\asq_foo.sav") against the file's
      // own device/parent rather than letting VFS fail on missing mount prefix.
      if (target_name.find(':') == std::string::npos &&
          !IsDevicePrefixedGuestPath(target_name)) {
        const io_helpers::RenameRelativeParts parts =
            io_helpers::SplitRenameRelativeGuestPath(target_name);
        vfs::Entry* anchor = nullptr;
        if (parts.from_device_root) {
          auto file_device = file->device();
          anchor = file_device ? file_device->ResolvePath("") : nullptr;
        } else {
          anchor = file_entry->parent();
        }
        vfs::Entry* new_parent =
            (anchor && !parts.base.empty()) ? anchor->ResolvePath(parts.base)
                                            : anchor;
        result = file->Rename(new_parent, parts.leaf, replace_existing);
      } else {
        result = file->Rename(target_path, replace_existing);
      }
      if (XFAILED(result)) {
        XELOGW(
            "NtSetInformationFile(XFileRenameInformation) failed: "
            "src='{}' dst='{}' replace={} status=0x{:08X}",
            file->path(), target_name, replace_existing,
            static_cast<uint32_t>(result));
      }
      break;
    }
    case XFileDispositionInformation: {
      auto entry = file->entry();
      if (!entry) {
        result = X_STATUS_FILE_CLOSED;
        break;
      }
      auto info = info_ptr.as<X_FILE_DISPOSITION_INFORMATION*>();
      const bool delete_on_close = info->delete_file != 0;
      const uint32_t disp_status = io_helpers::ValidateDeleteOnCloseDisposition(
          delete_on_close, entry->is_read_only(),
          (entry->attributes() & vfs::kFileAttributeDirectory) != 0,
          !entry->children().empty());
      if (disp_status != io_helpers::kIoStatusSuccess) {
        result = static_cast<X_STATUS>(disp_status);
        XELOGW(
            "NtSetInformationFile(XFileDispositionInformation): refused "
            "delete-on-close on '{}' status=0x{:08X}",
            file->path(), disp_status);
        break;
      }
      entry->SetForDeletion(delete_on_close);
      XELOGW("NtSetInformationFile set deleting flag for {} on close to: {}",
             file->path(), delete_on_close);
      break;
    }
    case XFilePositionInformation: {
      auto info = info_ptr.as<X_FILE_POSITION_INFORMATION*>();
      file->set_position(info->current_byte_offset);
      break;
    }
    case XFileAllocationInformation: {
      auto info = info_ptr.as<X_FILE_ALLOCATION_INFORMATION*>();
      if (!(file->file_access() &
            (xe::filesystem::FileAccess::kGenericWrite |
             xe::filesystem::FileAccess::kFileWriteData))) {
        result = X_STATUS_ACCESS_DENIED;
        break;
      }
      // The allocation rounds up to whole allocation units. A larger one
      // leaves the file size alone. A smaller one cuts the file to it.
      auto device = file->device();
      auto entry = file->entry();
      if (!entry || !device) {
        result = X_STATUS_FILE_CLOSED;
        break;
      }
      uint64_t allocation_size =
          xe::round_up(uint64_t(info->allocation_size),
                       uint64_t(entry->sectors_per_allocation_unit()) *
                           device->bytes_per_sector(),
                       false);
      uint64_t file_size = 0;
      kernel_state()->RunBlockingIo(
          [&]() {
            entry->update();
            file_size = entry->size();
          },
          GuestScheduler::BlockingCallClass::kConcurrent);
      if (allocation_size < file_size) {
        result = file->SetLength(allocation_size);
        kernel_state()->RunBlockingIo(
            [&]() { entry->update(); },
            GuestScheduler::BlockingCallClass::kConcurrent);
      }
      break;
    }
    case XFileEndOfFileInformation: {
      auto entry = file->entry();
      if (!entry) {
        result = X_STATUS_FILE_CLOSED;
        break;
      }
      auto info = info_ptr.as<X_FILE_END_OF_FILE_INFORMATION*>();
      result = file->SetLength(info->end_of_file);

      // Update the files vfs::Entry information
      kernel_state()->RunBlockingIo(
          [&]() { entry->update(); },
          GuestScheduler::BlockingCallClass::kConcurrent);
      break;
    }
    case XFileCompletionInformation: {
      // Info contains IO Completion handle and completion key
      auto info = info_ptr.as<X_FILE_COMPLETION_INFORMATION*>();
      auto handle = uint32_t(info->handle);
      auto key = uint32_t(info->key);
      auto port =
          kernel_state()->object_table()->LookupObject<XIOCompletion>(handle);
      // Only an async handle binds to a port. It binds once.
      if (file->is_synchronous() || file->HasCompletionPort()) {
        result = X_STATUS_INVALID_PARAMETER;
      } else if (!port) {
        result = X_STATUS_INVALID_HANDLE;
      } else if (!file->RegisterIOCompletionPort(key, port)) {
        result = X_STATUS_INVALID_PARAMETER;
      }
      break;
    }
    default:
      // Unsupported, for now.
      assert_always();
      break;
  }

  // A failed request leaves the status block alone.
  if (io_status_block && XSUCCEEDED(result)) {
    io_status_block->status = result;
    io_status_block->information = 0;
  }

  return result;
}
DECLARE_XBOXKRNL_EXPORT2(NtSetInformationFile, kFileSystem, kImplemented,
                         kHighFrequency);

uint32_t GetQueryVolumeInfoMinimumLength(uint32_t info_class) {
  switch (info_class) {
    case XFileFsVolumeInformation:
      return sizeof(X_FILE_FS_VOLUME_INFORMATION);
    case XFileFsSizeInformation:
      return sizeof(X_FILE_FS_SIZE_INFORMATION);
    case XFileFsDeviceInformation:
      return sizeof(X_FILE_FS_DEVICE_INFORMATION);
    case XFileFsAttributeInformation:
      return sizeof(X_FILE_FS_ATTRIBUTE_INFORMATION);
    // TODO(gibbed): structures to get the size of.
    default:
      XELOGW("Unimplemented Info Class: 0x{:08x}", info_class);
      return 0;
  }
}

dword_result_t NtQueryVolumeInformationFile_entry(
    dword_t file_handle, pointer_t<X_IO_STATUS_BLOCK> io_status_block_ptr,
    lpvoid_t info_ptr, dword_t info_length, dword_t info_class) {
  uint32_t minimum_length = GetQueryVolumeInfoMinimumLength(info_class);
  if (!minimum_length) {
    return X_STATUS_INVALID_INFO_CLASS;
  }

  if (info_length < minimum_length) {
    return X_STATUS_INFO_LENGTH_MISMATCH;
  }

  auto file = kernel_state()->object_table()->LookupObject<XFile>(file_handle);
  if (!file) {
    return X_STATUS_INVALID_HANDLE;
  }

  info_ptr.Zero(info_length);

  X_STATUS status = X_STATUS_SUCCESS;
  uint32_t out_length;

  switch (info_class) {
    case XFileFsVolumeInformation: {
      auto info = info_ptr.as<X_FILE_FS_VOLUME_INFORMATION*>();
      info->creation_time = 0;
      info->serial_number = 0;  // set for FATX, but we don't do that currently
      info->supports_objects = 0;
      info->label_length = 0;
      out_length = offsetof(X_FILE_FS_VOLUME_INFORMATION, label);
      break;
    }
    case XFileFsSizeInformation: {
      auto device = file->device();
      auto entry = file->entry();
      if (!entry || !device) {
        status = X_STATUS_FILE_CLOSED;
        out_length = 0;
        break;
      }
      auto info = info_ptr.as<X_FILE_FS_SIZE_INFORMATION*>();
      info->total_allocation_units = device->total_allocation_units();
      info->available_allocation_units = device->available_allocation_units();
      info->sectors_per_allocation_unit = entry->sectors_per_allocation_unit();
      info->bytes_per_sector = device->bytes_per_sector();
      // TODO(gibbed): sanity check, XCTD userland code seems to require this.
      assert_true(info->bytes_per_sector == 0x200);
      out_length = sizeof(*info);
      break;
    }
    case XFileFsAttributeInformation: {
      auto device = file->device();
      if (!device) {
        status = X_STATUS_FILE_CLOSED;
        out_length = 0;
        break;
      }
      const auto& name = device->name();
      auto info = info_ptr.as<X_FILE_FS_ATTRIBUTE_INFORMATION*>();
      info->attributes = device->attributes();
      info->component_name_max_length = device->component_name_max_length();
      info->name_length = uint32_t(name.size());
      if (info_length >= 12 + name.size()) {
        std::memcpy(info->name, name.data(), name.size());
        out_length =
            offsetof(X_FILE_FS_ATTRIBUTE_INFORMATION, name) + info->name_length;
      } else {
        status = X_STATUS_BUFFER_OVERFLOW;
        out_length = offsetof(X_FILE_FS_ATTRIBUTE_INFORMATION, name);
      }
      break;
    }
    case XFileFsDeviceInformation: {
      auto file_device = file->device();
      if (!file_device) {
        status = X_STATUS_FILE_CLOSED;
        out_length = 0;
        break;
      }
      auto info = info_ptr.as<X_FILE_FS_DEVICE_INFORMATION*>();
      XELOGW("Stub XFileFsDeviceInformation!");
      info->device_type =
          FILE_DEVICE_UNKNOWN;  // 415608D8 checks for FILE_DEVICE_EHSTOR;
      info->characteristics = 0;
      out_length = sizeof(X_FILE_FS_DEVICE_INFORMATION);
      break;
    }
    default: {
      assert_always();
      out_length = 0;
      break;
    }
  }

  if (io_status_block_ptr) {
    io_status_block_ptr->status = status;
    io_status_block_ptr->information = out_length;
  }

  return status;
}
DECLARE_XBOXKRNL_EXPORT1(NtQueryVolumeInformationFile, kFileSystem,
                         kImplemented);

}  // namespace xboxkrnl
}  // namespace kernel
}  // namespace xe

DECLARE_XBOXKRNL_EMPTY_REGISTER_EXPORTS(IoInfo);
