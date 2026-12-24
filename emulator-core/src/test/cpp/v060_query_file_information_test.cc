// v0.6.0: NtQueryInformationFile(XFileXctdCompressionInformation), which a title
// that decompresses XCTD files itself asks before reading one. The export is
// the production one, on files kept in memory.

#include "v060_kernel_export_host.h"

#include <algorithm>
#include <map>
#include <vector>

#include "xenia/kernel/guest_scheduler.h"
#include "xenia/kernel/xfile.h"

namespace xe::kernel {

class FileTable {
 public:
  template <typename T>
  object_ref<T> LookupObject(X_HANDLE handle) {
    const auto it = objects.find(handle);
    return retain_object<T>(
        it == objects.end() ? nullptr : static_cast<T*>(it->second));
  }
  std::map<X_HANDLE, XObject*> objects;
};

class KernelState {
 public:
  Memory* memory() const { return nullptr; }
  FileTable* object_table() { return &object_table_; }
  template <typename Fn>
  void RunBlockingIo(Fn&& fn, GuestScheduler::BlockingCallClass) {
    fn();
  }

 private:
  FileTable object_table_;
};

}  // namespace xe::kernel

#include "xenia/kernel/xboxkrnl/xboxkrnl_io_info.cc"

namespace xe {

namespace vfs {

Entry::Entry(Device* device, Entry* parent, const std::string_view path)
    : device_(device),
      parent_(parent),
      path_(path),
      absolute_path_(path),
      name_(path),
      attributes_(kFileAttributeNormal),
      size_(0),
      allocation_size_(0),
      create_timestamp_(0),
      access_timestamp_(0),
      write_timestamp_(0),
      delete_on_close_(false) {}
Entry::~Entry() = default;
bool Entry::is_read_only() const { return true; }
uint32_t Entry::sectors_per_allocation_unit() const { return 1; }
Entry* Entry::ResolvePath(const std::string_view) { return nullptr; }

}  // namespace vfs

size_t memory::allocation_granularity() { return 0x1000; }
const BaseHeap* Memory::LookupHeap(uint32_t) const { return nullptr; }
std::string path_to_utf8(const std::filesystem::path&) { return {}; }
bool filesystem::WildcardEngine::Match(const std::string_view) const {
  return false;
}
bool utf8::starts_with_case(const std::string_view, const std::string_view) {
  return false;
}

namespace kernel {

KernelState* kernel_state() {
  static KernelState state;
  return &state;
}

XObject::XObject(KernelState* kernel_state, Type type, bool host_object)
    : kernel_state_(kernel_state), pointer_ref_count_(1), type_(type) {}
XObject::~XObject() = default;
void XObject::Retain() { ++pointer_ref_count_; }
void XObject::Release() { --pointer_ref_count_; }

XFile::XFile(KernelState* kernel_state, vfs::File* file, bool synchronous,
             bool alertable, bool buffered)
    : XObject(kernel_state, kObjectType), file_(file) {}
XFile::~XFile() = default;
bool XFile::Save(ByteStream*) { return false; }
bool XFile::PostRestore() { return false; }
uint64_t XFile::position() const { return position_; }
void XFile::set_position(uint64_t value) { position_ = value; }
X_STATUS XFile::SetLength(size_t) { return X_STATUS_UNSUCCESSFUL; }
X_STATUS XFile::Rename(const std::filesystem::path, bool) {
  return X_STATUS_UNSUCCESSFUL;
}
X_STATUS XFile::Rename(vfs::Entry*, std::string_view, bool) {
  return X_STATUS_UNSUCCESSFUL;
}
bool XFile::RegisterIOCompletionPort(uint32_t, object_ref<XIOCompletion>) {
  return false;
}
bool XFile::HasCompletionPort() { return false; }

namespace xboxkrnl {
void xeObStripDosDevicesPrefix(std::string&) {}
}  // namespace xboxkrnl

}  // namespace kernel
}  // namespace xe

using namespace xe;
using namespace xe::kernel;

// A file of the title, with the handle it opened.
class TitleFile final : public vfs::Entry, public vfs::File {
 public:
  TitleFile(X_HANDLE handle, std::vector<uint8_t> data,
            uint32_t access = vfs::FileAccess::kGenericRead)
      : Entry(nullptr, nullptr, "game:\\" + std::to_string(handle)),
        File(access, this),
        data_(std::move(data)),
        handle_(handle),
        object_(kernel_state(), this, true, false, true) {
    size_ = data_.size();
    kernel_state()->object_table()->objects[handle] = &object_;
  }
  ~TitleFile() override {
    kernel_state()->object_table()->objects.erase(handle_);
  }

  void set_directory() { attributes_ = vfs::kFileAttributeDirectory; }
  void Rewrite(std::vector<uint8_t> data) {
    data_ = std::move(data);
    size_ = data_.size();
    ++write_timestamp_;
  }
  void OpenFor(uint32_t access) { file_access_ = access; }
  XFile& object() { return object_; }

  int reads = 0;
  X_STATUS read_status = X_STATUS_SUCCESS;

  // vfs::Entry
  X_STATUS Open(uint32_t, File**) override { return X_STATUS_UNSUCCESSFUL; }
  bool DeleteEntryInternal(Entry*) override { return false; }
  // vfs::File
  void Destroy() override {}
  X_STATUS ReadSync(std::span<uint8_t> buffer, size_t byte_offset,
                    size_t* out_bytes_read) override {
    ++reads;
    *out_bytes_read = 0;
    if (read_status == X_STATUS_SUCCESS && byte_offset < data_.size()) {
      *out_bytes_read = std::min(buffer.size(), data_.size() - byte_offset);
      std::copy_n(data_.begin() + byte_offset, *out_bytes_read, buffer.begin());
    }
    return read_status;
  }
  X_STATUS WriteSync(std::span<const uint8_t>, size_t, size_t*) override {
    return X_STATUS_UNSUCCESSFUL;
  }

 private:
  std::vector<uint8_t> data_;
  X_HANDLE handle_;
  XFile object_;
};

// What a query leaves in the title's memory, which starts filled with 0xCD.
struct Answer {
  uint32_t status;
  X_IO_STATUS_BLOCK block;
  uint8_t info[16];
  uint32_t value() const { return xe::load_and_swap<uint32_t>(info); }
  // Neither the status block nor the buffer from |offset| on were written.
  bool block_untouched() const {
    return block.status == 0xCDCDCDCD && block.information == 0xCDCDCDCD;
  }
  bool untouched_from(size_t offset) const {
    return std::all_of(info + offset, info + sizeof(info),
                       [](uint8_t byte) { return byte == 0xCD; });
  }
};

static Answer Query(X_HANDLE handle, uint32_t length,
                    uint32_t info_class = XFileXctdCompressionInformation) {
  Answer answer;
  std::memset(&answer, 0xCD, sizeof(answer));
  answer.status = xboxkrnl::NtQueryInformationFile_entry(
      handle, &answer.block, static_cast<void*>(answer.info), length,
      info_class);
  return answer;
}

static const std::vector<uint8_t> kXctd = {0x0F, 0xF5, 0x12, 0xED, 1, 2, 3, 4};
static const std::vector<uint8_t> kPlain = {'X', 'E', 'N', 'I', 'A', '3', '6'};

static void TestShortBuffer() {
  TitleFile file(0x100, kXctd);
  for (const uint32_t length : {0u, 1u, 3u}) {
    const Answer answer = Query(0x100, length);
    EXPORT_CHECK(answer.status == X_STATUS_INFO_LENGTH_MISMATCH);
    EXPORT_CHECK(answer.block_untouched() && answer.untouched_from(0));
  }
  EXPORT_CHECK(!file.reads);
}

static void TestValidBuffer() {
  TitleFile xctd(0x200, kXctd), plain(0x204, kPlain);
  xctd.object().set_position(5);

  Answer answer = Query(0x200, 4);
  EXPORT_CHECK(answer.status == X_STATUS_SUCCESS);
  EXPORT_CHECK(answer.value() == 1);
  EXPORT_CHECK(answer.block.status == X_STATUS_SUCCESS);
  EXPORT_CHECK(answer.block.information == 4);
  EXPORT_CHECK(answer.untouched_from(4));
  // The title reads the file from where it was.
  EXPORT_CHECK(xctd.object().position() == 5);

  answer = Query(0x204, 4);
  EXPORT_CHECK(answer.status == X_STATUS_SUCCESS);
  EXPORT_CHECK(answer.value() == 0);
  EXPORT_CHECK(answer.block.status == X_STATUS_SUCCESS);
  EXPORT_CHECK(answer.block.information == 4);

  // A longer buffer still gets the 4 bytes, and zeros up to its length.
  answer = Query(0x200, 12);
  EXPORT_CHECK(answer.status == X_STATUS_SUCCESS);
  EXPORT_CHECK(answer.value() == 1);
  EXPORT_CHECK(answer.block.information == 4);
  EXPORT_CHECK(std::all_of(answer.info + 4, answer.info + 12,
                           [](uint8_t byte) { return !byte; }));
  EXPORT_CHECK(answer.untouched_from(12));
}

static void TestFilesWithoutAHeader() {
  TitleFile tiny(0x300, {0x0F, 0xF5, 0x12}), folder(0x304, kXctd);
  folder.set_directory();
  for (const X_HANDLE handle : {0x300u, 0x304u}) {
    const Answer answer = Query(handle, 4);
    EXPORT_CHECK(answer.status == X_STATUS_SUCCESS && !answer.value());
    EXPORT_CHECK(answer.block.information == 4);
  }
  EXPORT_CHECK(!tiny.reads && !folder.reads);
}

// The answer is read once per file, but never from a read that did not happen.
static void TestWhatIsRemembered() {
  TitleFile file(0x400, kXctd, 0);
  EXPORT_CHECK(Query(0x400, 4).value() == 0 && !file.reads);
  file.OpenFor(vfs::FileAccess::kFileReadData);
  file.read_status = X_STATUS_UNSUCCESSFUL;
  Answer answer = Query(0x400, 4);
  EXPORT_CHECK(answer.status == X_STATUS_SUCCESS && !answer.value());
  file.read_status = X_STATUS_SUCCESS;
  EXPORT_CHECK(Query(0x400, 4).value() == 1 && file.reads == 2);
  EXPORT_CHECK(Query(0x400, 4).value() == 1 && file.reads == 2);
  file.Rewrite(kPlain);
  EXPORT_CHECK(Query(0x400, 4).value() == 0 && file.reads == 3);
}

static void TestQueriesThatFail() {
  Answer answer = Query(0x500, 4);
  EXPORT_CHECK(answer.status == X_STATUS_INVALID_HANDLE);
  EXPORT_CHECK(answer.block_untouched() && answer.untouched_from(0));

  // A restored handle whose file is gone.
  XFile detached(kernel_state(), nullptr, true, false, true);
  kernel_state()->object_table()->objects[0x504] = &detached;
  answer = Query(0x504, 4);
  EXPORT_CHECK(answer.status == X_STATUS_FILE_CLOSED);
  EXPORT_CHECK(answer.block_untouched());
  kernel_state()->object_table()->objects.erase(0x504);

  TitleFile file(0x508, kXctd);
  answer = Query(0x508, 4, XFileMaximumInformation);
  EXPORT_CHECK(answer.status == X_STATUS_INVALID_INFO_CLASS);
  EXPORT_CHECK(answer.block_untouched() && answer.untouched_from(0));
}

int main() {
  TestShortBuffer();
  TestValidBuffer();
  TestFilesWithoutAHeader();
  TestWhatIsRemembered();
  TestQueriesThatFail();

  std::printf("v060_query_file_information_test: PASS\n");
  return 0;
}
