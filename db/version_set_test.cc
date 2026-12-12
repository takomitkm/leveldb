// Copyright (c) 2011 The LevelDB Authors. All rights reserved.
// Use of this source code is governed by a BSD-style license that can be
// found in the LICENSE file. See the AUTHORS file for names of contributors.

#include "db/filename.h"
#include "db/log_writer.h"
#include "db/version_set.h"

#include <memory>

#include "gtest/gtest.h"
#include "db/table_cache.h"
#include "helpers/memenv/memenv.h"
#include "leveldb/env.h"
#include "port/port.h"
#include "util/logging.h"
#include "util/mutexlock.h"
#include "util/testutil.h"

namespace leveldb {

class FindFileTest : public testing::Test {
 public:
  FindFileTest() : disjoint_sorted_files_(true) {}

  ~FindFileTest() {
    for (int i = 0; i < files_.size(); i++) {
      delete files_[i];
    }
  }

  void Add(const char* smallest, const char* largest,
           SequenceNumber smallest_seq = 100,
           SequenceNumber largest_seq = 100) {
    FileMetaData* f = new FileMetaData;
    f->number = files_.size() + 1;
    f->smallest = InternalKey(smallest, smallest_seq, kTypeValue);
    f->largest = InternalKey(largest, largest_seq, kTypeValue);
    files_.push_back(f);
  }

  int Find(const char* key) {
    InternalKey target(key, 100, kTypeValue);
    InternalKeyComparator cmp(BytewiseComparator());
    return FindFile(cmp, files_, target.Encode());
  }

  bool Overlaps(const char* smallest, const char* largest) {
    InternalKeyComparator cmp(BytewiseComparator());
    Slice s(smallest != nullptr ? smallest : "");
    Slice l(largest != nullptr ? largest : "");
    return SomeFileOverlapsRange(cmp, disjoint_sorted_files_, files_,
                                 (smallest != nullptr ? &s : nullptr),
                                 (largest != nullptr ? &l : nullptr));
  }

  bool disjoint_sorted_files_;

 private:
  std::vector<FileMetaData*> files_;
};

TEST_F(FindFileTest, Empty) {
  ASSERT_EQ(0, Find("foo"));
  ASSERT_TRUE(!Overlaps("a", "z"));
  ASSERT_TRUE(!Overlaps(nullptr, "z"));
  ASSERT_TRUE(!Overlaps("a", nullptr));
  ASSERT_TRUE(!Overlaps(nullptr, nullptr));
}

TEST_F(FindFileTest, Single) {
  Add("p", "q");
  ASSERT_EQ(0, Find("a"));
  ASSERT_EQ(0, Find("p"));
  ASSERT_EQ(0, Find("p1"));
  ASSERT_EQ(0, Find("q"));
  ASSERT_EQ(1, Find("q1"));
  ASSERT_EQ(1, Find("z"));

  ASSERT_TRUE(!Overlaps("a", "b"));
  ASSERT_TRUE(!Overlaps("z1", "z2"));
  ASSERT_TRUE(Overlaps("a", "p"));
  ASSERT_TRUE(Overlaps("a", "q"));
  ASSERT_TRUE(Overlaps("a", "z"));
  ASSERT_TRUE(Overlaps("p", "p1"));
  ASSERT_TRUE(Overlaps("p", "q"));
  ASSERT_TRUE(Overlaps("p", "z"));
  ASSERT_TRUE(Overlaps("p1", "p2"));
  ASSERT_TRUE(Overlaps("p1", "z"));
  ASSERT_TRUE(Overlaps("q", "q"));
  ASSERT_TRUE(Overlaps("q", "q1"));

  ASSERT_TRUE(!Overlaps(nullptr, "j"));
  ASSERT_TRUE(!Overlaps("r", nullptr));
  ASSERT_TRUE(Overlaps(nullptr, "p"));
  ASSERT_TRUE(Overlaps(nullptr, "p1"));
  ASSERT_TRUE(Overlaps("q", nullptr));
  ASSERT_TRUE(Overlaps(nullptr, nullptr));
}

TEST_F(FindFileTest, Multiple) {
  Add("150", "200");
  Add("200", "250");
  Add("300", "350");
  Add("400", "450");
  ASSERT_EQ(0, Find("100"));
  ASSERT_EQ(0, Find("150"));
  ASSERT_EQ(0, Find("151"));
  ASSERT_EQ(0, Find("199"));
  ASSERT_EQ(0, Find("200"));
  ASSERT_EQ(1, Find("201"));
  ASSERT_EQ(1, Find("249"));
  ASSERT_EQ(1, Find("250"));
  ASSERT_EQ(2, Find("251"));
  ASSERT_EQ(2, Find("299"));
  ASSERT_EQ(2, Find("300"));
  ASSERT_EQ(2, Find("349"));
  ASSERT_EQ(2, Find("350"));
  ASSERT_EQ(3, Find("351"));
  ASSERT_EQ(3, Find("400"));
  ASSERT_EQ(3, Find("450"));
  ASSERT_EQ(4, Find("451"));

  ASSERT_TRUE(!Overlaps("100", "149"));
  ASSERT_TRUE(!Overlaps("251", "299"));
  ASSERT_TRUE(!Overlaps("451", "500"));
  ASSERT_TRUE(!Overlaps("351", "399"));

  ASSERT_TRUE(Overlaps("100", "150"));
  ASSERT_TRUE(Overlaps("100", "200"));
  ASSERT_TRUE(Overlaps("100", "300"));
  ASSERT_TRUE(Overlaps("100", "400"));
  ASSERT_TRUE(Overlaps("100", "500"));
  ASSERT_TRUE(Overlaps("375", "400"));
  ASSERT_TRUE(Overlaps("450", "450"));
  ASSERT_TRUE(Overlaps("450", "500"));
}

TEST_F(FindFileTest, MultipleNullBoundaries) {
  Add("150", "200");
  Add("200", "250");
  Add("300", "350");
  Add("400", "450");
  ASSERT_TRUE(!Overlaps(nullptr, "149"));
  ASSERT_TRUE(!Overlaps("451", nullptr));
  ASSERT_TRUE(Overlaps(nullptr, nullptr));
  ASSERT_TRUE(Overlaps(nullptr, "150"));
  ASSERT_TRUE(Overlaps(nullptr, "199"));
  ASSERT_TRUE(Overlaps(nullptr, "200"));
  ASSERT_TRUE(Overlaps(nullptr, "201"));
  ASSERT_TRUE(Overlaps(nullptr, "400"));
  ASSERT_TRUE(Overlaps(nullptr, "800"));
  ASSERT_TRUE(Overlaps("100", nullptr));
  ASSERT_TRUE(Overlaps("200", nullptr));
  ASSERT_TRUE(Overlaps("449", nullptr));
  ASSERT_TRUE(Overlaps("450", nullptr));
}

TEST_F(FindFileTest, OverlapSequenceChecks) {
  Add("200", "200", 5000, 3000);
  ASSERT_TRUE(!Overlaps("199", "199"));
  ASSERT_TRUE(!Overlaps("201", "300"));
  ASSERT_TRUE(Overlaps("200", "200"));
  ASSERT_TRUE(Overlaps("190", "200"));
  ASSERT_TRUE(Overlaps("200", "210"));
}

TEST_F(FindFileTest, OverlappingFiles) {
  Add("150", "600");
  Add("400", "500");
  disjoint_sorted_files_ = false;
  ASSERT_TRUE(!Overlaps("100", "149"));
  ASSERT_TRUE(!Overlaps("601", "700"));
  ASSERT_TRUE(Overlaps("100", "150"));
  ASSERT_TRUE(Overlaps("100", "200"));
  ASSERT_TRUE(Overlaps("100", "300"));
  ASSERT_TRUE(Overlaps("100", "400"));
  ASSERT_TRUE(Overlaps("100", "500"));
  ASSERT_TRUE(Overlaps("375", "400"));
  ASSERT_TRUE(Overlaps("450", "450"));
  ASSERT_TRUE(Overlaps("450", "500"));
  ASSERT_TRUE(Overlaps("450", "700"));
  ASSERT_TRUE(Overlaps("600", "700"));
}

void AddBoundaryInputs(const InternalKeyComparator& icmp,
                       const std::vector<FileMetaData*>& level_files,
                       std::vector<FileMetaData*>* compaction_files);

class AddBoundaryInputsTest : public testing::Test {
 public:
  std::vector<FileMetaData*> level_files_;
  std::vector<FileMetaData*> compaction_files_;
  std::vector<FileMetaData*> all_files_;
  InternalKeyComparator icmp_;

  AddBoundaryInputsTest() : icmp_(BytewiseComparator()) {}

  ~AddBoundaryInputsTest() {
    for (size_t i = 0; i < all_files_.size(); ++i) {
      delete all_files_[i];
    }
    all_files_.clear();
  }

  FileMetaData* CreateFileMetaData(uint64_t number, InternalKey smallest,
                                   InternalKey largest) {
    FileMetaData* f = new FileMetaData();
    f->number = number;
    f->smallest = smallest;
    f->largest = largest;
    all_files_.push_back(f);
    return f;
  }
};

TEST_F(AddBoundaryInputsTest, TestEmptyFileSets) {
  AddBoundaryInputs(icmp_, level_files_, &compaction_files_);
  ASSERT_TRUE(compaction_files_.empty());
  ASSERT_TRUE(level_files_.empty());
}

TEST_F(AddBoundaryInputsTest, TestEmptyLevelFiles) {
  FileMetaData* f1 =
      CreateFileMetaData(1, InternalKey("100", 2, kTypeValue),
                         InternalKey(InternalKey("100", 1, kTypeValue)));
  compaction_files_.push_back(f1);

  AddBoundaryInputs(icmp_, level_files_, &compaction_files_);
  ASSERT_EQ(1, compaction_files_.size());
  ASSERT_EQ(f1, compaction_files_[0]);
  ASSERT_TRUE(level_files_.empty());
}

TEST_F(AddBoundaryInputsTest, TestEmptyCompactionFiles) {
  FileMetaData* f1 =
      CreateFileMetaData(1, InternalKey("100", 2, kTypeValue),
                         InternalKey(InternalKey("100", 1, kTypeValue)));
  level_files_.push_back(f1);

  AddBoundaryInputs(icmp_, level_files_, &compaction_files_);
  ASSERT_TRUE(compaction_files_.empty());
  ASSERT_EQ(1, level_files_.size());
  ASSERT_EQ(f1, level_files_[0]);
}

TEST_F(AddBoundaryInputsTest, TestNoBoundaryFiles) {
  FileMetaData* f1 =
      CreateFileMetaData(1, InternalKey("100", 2, kTypeValue),
                         InternalKey(InternalKey("100", 1, kTypeValue)));
  FileMetaData* f2 =
      CreateFileMetaData(1, InternalKey("200", 2, kTypeValue),
                         InternalKey(InternalKey("200", 1, kTypeValue)));
  FileMetaData* f3 =
      CreateFileMetaData(1, InternalKey("300", 2, kTypeValue),
                         InternalKey(InternalKey("300", 1, kTypeValue)));

  level_files_.push_back(f3);
  level_files_.push_back(f2);
  level_files_.push_back(f1);
  compaction_files_.push_back(f2);
  compaction_files_.push_back(f3);

  AddBoundaryInputs(icmp_, level_files_, &compaction_files_);
  ASSERT_EQ(2, compaction_files_.size());
}

TEST_F(AddBoundaryInputsTest, TestOneBoundaryFiles) {
  FileMetaData* f1 =
      CreateFileMetaData(1, InternalKey("100", 3, kTypeValue),
                         InternalKey(InternalKey("100", 2, kTypeValue)));
  FileMetaData* f2 =
      CreateFileMetaData(1, InternalKey("100", 1, kTypeValue),
                         InternalKey(InternalKey("200", 3, kTypeValue)));
  FileMetaData* f3 =
      CreateFileMetaData(1, InternalKey("300", 2, kTypeValue),
                         InternalKey(InternalKey("300", 1, kTypeValue)));

  level_files_.push_back(f3);
  level_files_.push_back(f2);
  level_files_.push_back(f1);
  compaction_files_.push_back(f1);

  AddBoundaryInputs(icmp_, level_files_, &compaction_files_);
  ASSERT_EQ(2, compaction_files_.size());
  ASSERT_EQ(f1, compaction_files_[0]);
  ASSERT_EQ(f2, compaction_files_[1]);
}

TEST_F(AddBoundaryInputsTest, TestTwoBoundaryFiles) {
  FileMetaData* f1 =
      CreateFileMetaData(1, InternalKey("100", 6, kTypeValue),
                         InternalKey(InternalKey("100", 5, kTypeValue)));
  FileMetaData* f2 =
      CreateFileMetaData(1, InternalKey("100", 2, kTypeValue),
                         InternalKey(InternalKey("300", 1, kTypeValue)));
  FileMetaData* f3 =
      CreateFileMetaData(1, InternalKey("100", 4, kTypeValue),
                         InternalKey(InternalKey("100", 3, kTypeValue)));

  level_files_.push_back(f2);
  level_files_.push_back(f3);
  level_files_.push_back(f1);
  compaction_files_.push_back(f1);

  AddBoundaryInputs(icmp_, level_files_, &compaction_files_);
  ASSERT_EQ(3, compaction_files_.size());
  ASSERT_EQ(f1, compaction_files_[0]);
  ASSERT_EQ(f3, compaction_files_[1]);
  ASSERT_EQ(f2, compaction_files_[2]);
}

TEST_F(AddBoundaryInputsTest, TestDisjoinFilePointers) {
  FileMetaData* f1 =
      CreateFileMetaData(1, InternalKey("100", 6, kTypeValue),
                         InternalKey(InternalKey("100", 5, kTypeValue)));
  FileMetaData* f2 =
      CreateFileMetaData(1, InternalKey("100", 6, kTypeValue),
                         InternalKey(InternalKey("100", 5, kTypeValue)));
  FileMetaData* f3 =
      CreateFileMetaData(1, InternalKey("100", 2, kTypeValue),
                         InternalKey(InternalKey("300", 1, kTypeValue)));
  FileMetaData* f4 =
      CreateFileMetaData(1, InternalKey("100", 4, kTypeValue),
                         InternalKey(InternalKey("100", 3, kTypeValue)));

  level_files_.push_back(f2);
  level_files_.push_back(f3);
  level_files_.push_back(f4);

  compaction_files_.push_back(f1);

  AddBoundaryInputs(icmp_, level_files_, &compaction_files_);
  ASSERT_EQ(3, compaction_files_.size());
  ASSERT_EQ(f1, compaction_files_[0]);
  ASSERT_EQ(f4, compaction_files_[1]);
  ASSERT_EQ(f3, compaction_files_[2]);
}


// Fault-injection coverage for the CURRENT publication failure path.  These
// tests use MemEnv + EnvWrapper so no real files or permissions are touched.
// They exercise SetCurrentFile()/LogAndApply() at the Env boundary; they do
// not model Windows NTFS behaviour.
namespace {
enum class PublishFault {
  kNone,
  kRenameBeforeMutation,  // RenameFile fails, namespace unchanged
  kCURRENTReplaced,       // rename commits and CURRENT points at the new
                          // MANIFEST, but the caller still sees an error
};

class PublishFaultEnv : public EnvWrapper {
 public:
  explicit PublishFaultEnv(Env* base) : EnvWrapper(base) {}
  void set_fault(PublishFault fault) { fault_ = fault; }

  Status RenameFile(const std::string& src, const std::string& dst) override {
    if (fault_ == PublishFault::kRenameBeforeMutation &&
        dst.find("CURRENT") != std::string::npos) {
      return Status::IOError("injected CURRENT rename failure");
    }
    Status s = EnvWrapper::RenameFile(src, dst);
    if (s.ok() && fault_ == PublishFault::kCURRENTReplaced &&
        dst.find("CURRENT") != std::string::npos) {
      // Emulate a post-rename open/flush failure: the namespace change is
      // already visible even though the caller gets an error.
      return Status::IOError("injected post-CURRENT-rename failure");
    }
    return s;
  }

 private:
  PublishFault fault_ = PublishFault::kNone;
};

class CurrentPublishTest : public testing::Test {
 public:
  CurrentPublishTest()
      : dbname_("test_current_publish"),
        memenv_(NewMemEnv(Env::Default())),
        fault_env_(memenv_),
        icmp_(BytewiseComparator()) {}

  ~CurrentPublishTest() override { delete memenv_; }

  void SetUp() override {
    // VersionSet captures options.env at construction, so the fault env must
    // be installed before the VersionSet (and its TableCache) are built.
    options_.env = &fault_env_;
    cache_ = std::make_unique<TableCache>(dbname_, options_, 8);
    versions_ = std::make_unique<VersionSet>(dbname_, &options_, cache_.get(),
                                             &icmp_);
  }

 protected:
  const std::string dbname_;
  Env* memenv_;
  PublishFaultEnv fault_env_;
  Options options_;
  InternalKeyComparator icmp_;
  std::unique_ptr<TableCache> cache_;
  std::unique_ptr<VersionSet> versions_;

  Status ApplyWithNewManifest() {
    VersionEdit edit;
    edit.SetComparatorName(icmp_.user_comparator()->Name());
    edit.SetLogNumber(0);
    edit.SetNextFile(2);
    edit.SetLastSequence(0);
    port::Mutex mu;
    MutexLock l(&mu);
    return versions_->LogAndApply(&edit, &mu);
  }

  Status SetCurrentDirect(uint64_t number) {
    return SetCurrentFile(&fault_env_, dbname_, number);
  }

  std::string CurrentContents() {
    std::string current;
    if (!ReadFileToString(&fault_env_, CurrentFileName(dbname_), &current).ok()) {
      return std::string();
    }
    if (!current.empty() && current.back() == '\n') current.pop_back();
    return current;
  }

};

// A: failure before publication must leave CURRENT and its MANIFEST intact.
TEST_F(CurrentPublishTest, RenameFailsBeforePublication) {
  fault_env_.set_fault(PublishFault::kRenameBeforeMutation);
  Status s = SetCurrentDirect(1);  // no new MANIFEST; ONLY CURRENT rename fails
  ASSERT_TRUE(!s.ok()) << s.ToString();
  ASSERT_FALSE(fault_env_.FileExists(CurrentFileName(dbname_)));
}

// B: rename succeeded but the post-rename step failed.  The new target is
// visible and must not be cleaned up as if publication never happened.
TEST_F(CurrentPublishTest, RenameSucceedsThenPostRenameFailureRetainsTarget) {
  // Pre-create the MANIFEST that CURRENT will name, so the assertion checks
  // the cleanup decision rather than a missing fixture file.
  WritableFile* f = nullptr;
  ASSERT_LEVELDB_OK(fault_env_.NewWritableFile(
      dbname_ + "/MANIFEST-000001", &f));
  ASSERT_LEVELDB_OK(f->Close());
  delete f;
  fault_env_.set_fault(PublishFault::kCURRENTReplaced);
  Status s = SetCurrentDirect(1);
  ASSERT_TRUE(!s.ok()) << s.ToString();
  std::string current = CurrentContents();
  ASSERT_EQ("MANIFEST-000001", current);
  ASSERT_TRUE(fault_env_.FileExists(dbname_ + "/" + current));
}

// C: same as B but the write target is a fresh file (not replacing an old
// CURRENT).  It remains visible and points at an existing MANIFEST.
TEST_F(CurrentPublishTest, NewNamePublicationFailureRetainsReferencedFile) {
  fault_env_.set_fault(PublishFault::kCURRENTReplaced);
  // Pre-create the MANIFEST that SetCurrentFile will name.
  WritableFile* f = nullptr;
  ASSERT_LEVELDB_OK(fault_env_.NewWritableFile(
      dbname_ + "/MANIFEST-000002", &f));
  ASSERT_LEVELDB_OK(f->Close());
  delete f;
  Status s = SetCurrentDirect(2);
  ASSERT_TRUE(!s.ok()) << s.ToString();
  ASSERT_EQ("MANIFEST-000002", CurrentContents());
  ASSERT_TRUE(fault_env_.FileExists(dbname_ + "/MANIFEST-000002"));
}

// D2: the LogAndApply cleanup path itself must not delete a MANIFEST once
// SetCurrentFile() has been entered.  Use a fault that fails an operation
// *after* the CURRENT rename but still inside LogAndApply by failing the
// descriptor Sync on a second LogAndApply call (descriptor_log_ already set).
// Here we exercise the simpler variant: a fresh VersionSet whose SetCurrentFile
// fails after rename, via the same PublishFaultEnv.
TEST_F(CurrentPublishTest, LogAndApplyRetainsManifestAfterPublishAttempt) {
  // Recover() is called first so manifest_file_number_ is valid (a fresh
  // VersionSet has 0, which trips the DescriptorFileName() assert in Debug).
  // reuse_logs=false makes Recover leave descriptor_log_ empty so the next
  // LogAndApply creates a new MANIFEST and exercises the cleanup branch.
  WritableFile* file = nullptr;
  ASSERT_LEVELDB_OK(fault_env_.NewWritableFile(
      dbname_ + "/MANIFEST-000001", &file));
  log::Writer writer(file);
  VersionEdit initial;
  initial.SetComparatorName(icmp_.user_comparator()->Name());
  initial.SetLogNumber(0);
  initial.SetNextFile(2);
  initial.SetLastSequence(0);
  std::string record;
  initial.EncodeTo(&record);
  ASSERT_LEVELDB_OK(writer.AddRecord(record));
  ASSERT_LEVELDB_OK(file->Sync());
  delete file;
  ASSERT_LEVELDB_OK(WriteStringToFile(&fault_env_, "MANIFEST-000001\n",
                                      CurrentFileName(dbname_)));
  options_.reuse_logs = false;
  bool save_manifest = false;
  ASSERT_LEVELDB_OK(versions_->Recover(&save_manifest));

  fault_env_.set_fault(PublishFault::kCURRENTReplaced);
  Status s = ApplyWithNewManifest();
  ASSERT_TRUE(!s.ok()) << s.ToString();
  std::string current = CurrentContents();
  ASSERT_FALSE(current.empty());
  ASSERT_TRUE(fault_env_.FileExists(dbname_ + "/" + current))
      << "CURRENT points at " << current
      << " but that MANIFEST is missing; publication was attempted, so the"
      << " MANIFEST must not have been deleted";
}

// D: normal success.
TEST_F(CurrentPublishTest, NormalSuccessPointsAtExistingManifest) {
  fault_env_.set_fault(PublishFault::kNone);
  WritableFile* f = nullptr;
  ASSERT_LEVELDB_OK(fault_env_.NewWritableFile(
      dbname_ + "/MANIFEST-000003", &f));
  ASSERT_LEVELDB_OK(f->Close());
  delete f;
  ASSERT_LEVELDB_OK(SetCurrentDirect(3));
  ASSERT_EQ("MANIFEST-000003", CurrentContents());
  ASSERT_TRUE(fault_env_.FileExists(dbname_ + "/MANIFEST-000003"));
}
}  // namespace


}  // namespace leveldb
