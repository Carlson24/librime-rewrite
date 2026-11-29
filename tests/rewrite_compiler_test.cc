//
// Copyright RIME Developers
// Distributed under the BSD License
//
#include <gtest/gtest.h>

#include <filesystem>
#include <fstream>
#include <string>

#include <rime/config.h>
#include <rime/deployer.h>

#include "rewrite_compiler.h"
#include "rewrite_store.h"

using namespace rime;

namespace {

namespace fs = std::filesystem;

class RewriteCompilerTest : public ::testing::Test {
 protected:
  void SetUp() override {
    std::error_code ec;
    fs::remove_all(root_, ec);
    fs::create_directories(root_ / "data", ec);
    fs::create_directories(root_ / "rewriter", ec);
    fs::create_directories(root_ / "build", ec);
    deployer_.shared_data_dir = root_;
    deployer_.user_data_dir = root_;
    deployer_.prebuilt_data_dir = root_ / "prebuilt";
    deployer_.staging_dir = root_ / "build";
  }

  void TearDown() override {
    std::error_code ec;
    fs::remove_all(root_, ec);
  }

  void WriteFile(const string& relative, const string& content) {
    std::ofstream out(root_ / path(relative));
    out << content;
  }

  the<Config> LoadConfig(const string& file_name, const string& content) {
    WriteFile(file_name, content);
    auto config = std::make_unique<Config>();
    if (!config->LoadFromFile(root_ / file_name)) {
      return nullptr;
    }
    return config;
  }

  const path root_{"rewrite_compiler_test"};
  Deployer deployer_;
};

}  // namespace

TEST_F(RewriteCompilerTest, CompilesInlineFiles) {
  WriteFile("data/emoji.txt", "甲\t乙\n");
  auto config = LoadConfig("schema.yaml",
                           "engine:\n"
                           "  filters:\n"
                           "    - rewriter@emoji\n"
                           "emoji:\n"
                           "  files: [data/emoji.txt]\n");
  ASSERT_TRUE(config);

  RewriteCompiler compiler(&deployer_);
  ASSERT_TRUE(compiler.CollectSchema("schema_a", config.get()));
  ASSERT_TRUE(compiler.Validate());
  ASSERT_TRUE(compiler.BuildAll());

  auto store = RewriteStore::Open(deployer_.staging_dir / "emoji.rewrite.bin");
  ASSERT_TRUE(store);
  vector<string> values;
  ASSERT_TRUE(store->Lookup("甲", &values));
  EXPECT_EQ((vector<string>{"乙"}), values);
}

TEST_F(RewriteCompilerTest, CompilesPreset) {
  WriteFile("rewriter/presets.yaml",
            "version: 1\n"
            "presets:\n"
            "  s2t:\n"
            "    - base\n"
            "stages:\n"
            "  base:\n"
            "    files: [base.txt]\n");
  WriteFile("rewriter/base.txt", "甲\t乙\n");
  auto config = LoadConfig("schema.yaml",
                           "engine:\n"
                           "  filters:\n"
                           "    - rewriter@emoji\n"
                           "emoji:\n"
                           "  preset: s2t\n");
  ASSERT_TRUE(config);

  RewriteCompiler compiler(&deployer_);
  ASSERT_TRUE(compiler.CollectSchema("schema_a", config.get()));
  ASSERT_TRUE(compiler.BuildAll());

  auto store = RewriteStore::Open(deployer_.staging_dir / "emoji.rewrite.bin");
  ASSERT_TRUE(store);
  vector<string> values;
  ASSERT_TRUE(store->Lookup("甲", &values));
  EXPECT_EQ((vector<string>{"乙"}), values);
}

TEST_F(RewriteCompilerTest, CompilesMapFilterEntry) {
  WriteFile("data/emoji.txt", "甲\t乙\n");
  auto config = LoadConfig("schema.yaml",
                           "engine:\n"
                           "  filters:\n"
                           "    - name: rewriter@emoji\n"
                           "emoji:\n"
                           "  files: [data/emoji.txt]\n");
  ASSERT_TRUE(config);

  RewriteCompiler compiler(&deployer_);
  ASSERT_TRUE(compiler.CollectSchema("schema_a", config.get()));
  ASSERT_TRUE(compiler.BuildAll());
  EXPECT_TRUE(fs::exists(deployer_.staging_dir / "emoji.rewrite.bin"));
}

TEST_F(RewriteCompilerTest, CompilesKeyXlit) {
  WriteFile("data/emoji.txt", "jys\t乙\n");
  auto config = LoadConfig("schema.yaml",
                           "engine:\n"
                           "  filters:\n"
                           "    - rewriter@emoji\n"
                           "emoji:\n"
                           "  key_xlit: jys>597\n"
                           "  files: [data/emoji.txt]\n");
  ASSERT_TRUE(config);

  RewriteCompiler compiler(&deployer_);
  ASSERT_TRUE(compiler.CollectSchema("schema_a", config.get()));
  ASSERT_TRUE(compiler.BuildAll());

  auto store = RewriteStore::Open(deployer_.staging_dir / "emoji.rewrite.bin");
  ASSERT_TRUE(store);
  vector<string> values;
  ASSERT_TRUE(store->Lookup("597", &values));
  EXPECT_EQ((vector<string>{"乙"}), values);
  vector<RewriteResult> rewritten;
  ASSERT_TRUE(store->LookupWithPreedit("597", &rewritten));
  ASSERT_EQ(1u, rewritten.size());
  EXPECT_EQ("jys", rewritten[0].preedit);
}

TEST_F(RewriteCompilerTest, RejectsBareRewriter) {
  auto config = LoadConfig("schema.yaml",
                           "engine:\n"
                           "  filters:\n"
                           "    - rewriter\n");
  ASSERT_TRUE(config);

  RewriteCompiler compiler(&deployer_);
  EXPECT_FALSE(compiler.CollectSchema("schema_a", config.get()));
}

TEST_F(RewriteCompilerTest, RejectsMissingSection) {
  auto config = LoadConfig("schema.yaml",
                           "engine:\n"
                           "  filters:\n"
                           "    - rewriter@emoji\n");
  ASSERT_TRUE(config);

  RewriteCompiler compiler(&deployer_);
  EXPECT_FALSE(compiler.CollectSchema("schema_a", config.get()));
}

TEST_F(RewriteCompilerTest, RejectsDuplicateSourceKind) {
  WriteFile("data/emoji.txt", "甲\t乙\n");
  auto config = LoadConfig("schema.yaml",
                           "engine:\n"
                           "  filters:\n"
                           "    - rewriter@emoji\n"
                           "emoji:\n"
                           "  files: [data/emoji.txt]\n"
                           "  preset: s2t\n");
  ASSERT_TRUE(config);

  RewriteCompiler compiler(&deployer_);
  EXPECT_FALSE(compiler.CollectSchema("schema_a", config.get()));
}

TEST_F(RewriteCompilerTest, RejectsPathTraversal) {
  auto config = LoadConfig("schema.yaml",
                           "engine:\n"
                           "  filters:\n"
                           "    - rewriter@emoji\n"
                           "emoji:\n"
                           "  files: [../emoji.txt]\n");
  ASSERT_TRUE(config);

  RewriteCompiler compiler(&deployer_);
  EXPECT_FALSE(compiler.CollectSchema("schema_a", config.get()));
}

TEST_F(RewriteCompilerTest, ReusesIdenticalResourcesAcrossSchemas) {
  WriteFile("data/a.txt", "甲\t乙\n");
  WriteFile("data/b.txt", "甲\t乙\n");
  auto config_a = LoadConfig("schema_a.yaml",
                             "engine:\n"
                             "  filters:\n"
                             "    - rewriter@emoji\n"
                             "emoji:\n"
                             "  files: [data/a.txt]\n");
  auto config_b = LoadConfig("schema_b.yaml",
                             "engine:\n"
                             "  filters:\n"
                             "    - rewriter@emoji\n"
                             "emoji:\n"
                             "  files: [data/b.txt]\n");
  ASSERT_TRUE(config_a);
  ASSERT_TRUE(config_b);

  RewriteCompiler compiler(&deployer_);
  ASSERT_TRUE(compiler.CollectSchema("schema_a", config_a.get()));
  ASSERT_TRUE(compiler.CollectSchema("schema_b", config_b.get()));
  ASSERT_TRUE(compiler.Validate());
  ASSERT_TRUE(compiler.BuildAll());
}

TEST_F(RewriteCompilerTest, RejectsConflictingResourcesAcrossSchemas) {
  WriteFile("data/a.txt", "甲\t乙\n");
  WriteFile("data/b.txt", "甲\t丙\n");
  auto config_a = LoadConfig("schema_a.yaml",
                             "engine:\n"
                             "  filters:\n"
                             "    - rewriter@emoji\n"
                             "emoji:\n"
                             "  files: [data/a.txt]\n");
  auto config_b = LoadConfig("schema_b.yaml",
                             "engine:\n"
                             "  filters:\n"
                             "    - rewriter@emoji\n"
                             "emoji:\n"
                             "  files: [data/b.txt]\n");
  ASSERT_TRUE(config_a);
  ASSERT_TRUE(config_b);

  RewriteCompiler compiler(&deployer_);
  ASSERT_TRUE(compiler.CollectSchema("schema_a", config_a.get()));
  EXPECT_FALSE(compiler.CollectSchema("schema_b", config_b.get()));
}

TEST_F(RewriteCompilerTest, FailedBuildPreservesOldResources) {
  WriteFile("data/old.txt", "甲\t旧\n");
  WriteFile("data/new.txt", "甲\t新\n");
  WriteFile("data/bad.txt", "malformed\n");
  auto old_config = LoadConfig("old.yaml",
                               "engine:\n"
                               "  filters:\n"
                               "    - rewriter@good\n"
                               "good:\n"
                               "  files: [data/old.txt]\n");
  ASSERT_TRUE(old_config);
  {
    RewriteCompiler old_compiler(&deployer_);
    ASSERT_TRUE(old_compiler.CollectSchema("schema_old", old_config.get()));
    ASSERT_TRUE(old_compiler.BuildAll());
  }

  auto config = LoadConfig("schema.yaml",
                           "engine:\n"
                           "  filters:\n"
                           "    - rewriter@good\n"
                           "    - rewriter@bad\n"
                           "good:\n"
                           "  files: [data/new.txt]\n"
                           "bad:\n"
                           "  files: [data/bad.txt]\n");
  ASSERT_TRUE(config);

  RewriteCompiler compiler(&deployer_);
  ASSERT_TRUE(compiler.CollectSchema("schema_a", config.get()));
  EXPECT_FALSE(compiler.BuildAll());

  auto store = RewriteStore::Open(deployer_.staging_dir / "good.rewrite.bin");
  ASSERT_TRUE(store);
  vector<string> values;
  ASSERT_TRUE(store->Lookup("甲", &values));
  EXPECT_EQ((vector<string>{"旧"}), values);
}

TEST_F(RewriteCompilerTest, BuildForSchemaLeavesOtherResources) {
  WriteFile("data/a.txt", "甲\t乙\n");
  WriteFile("data/b.txt", "丙\t丁\n");
  auto config_a = LoadConfig("schema_a.yaml",
                             "engine:\n"
                             "  filters:\n"
                             "    - rewriter@a\n"
                             "a:\n"
                             "  files: [data/a.txt]\n");
  auto config_b = LoadConfig("schema_b.yaml",
                             "engine:\n"
                             "  filters:\n"
                             "    - rewriter@b\n"
                             "b:\n"
                             "  files: [data/b.txt]\n");
  ASSERT_TRUE(config_a);
  ASSERT_TRUE(config_b);

  RewriteCompiler compiler(&deployer_);
  ASSERT_TRUE(compiler.CollectSchema("schema_a", config_a.get()));
  ASSERT_TRUE(compiler.CollectSchema("schema_b", config_b.get()));
  ASSERT_TRUE(compiler.BuildForSchema("schema_a"));
  EXPECT_TRUE(fs::exists(deployer_.staging_dir / "a.rewrite.bin"));
  EXPECT_FALSE(fs::exists(deployer_.staging_dir / "b.rewrite.bin"));
}

TEST_F(RewriteCompilerTest, BuildAllRemovesStaleResources) {
  WriteFile("data/a.txt", "甲\t乙\n");
  auto config_a = LoadConfig("schema_a.yaml",
                             "engine:\n"
                             "  filters:\n"
                             "    - rewriter@a\n"
                             "a:\n"
                             "  files: [data/a.txt]\n");
  ASSERT_TRUE(config_a);
  {
    RewriteCompiler compiler(&deployer_);
    ASSERT_TRUE(compiler.CollectSchema("schema_a", config_a.get()));
    ASSERT_TRUE(compiler.BuildAll());
  }
  ASSERT_TRUE(fs::exists(deployer_.staging_dir / "a.rewrite.bin"));

  auto empty_config = LoadConfig("empty.yaml", "engine:\n  filters: []\n");
  ASSERT_TRUE(empty_config);
  RewriteCompiler compiler(&deployer_);
  ASSERT_TRUE(compiler.CollectSchema("schema_empty", empty_config.get()));
  ASSERT_TRUE(compiler.BuildAll());
  EXPECT_FALSE(fs::exists(deployer_.staging_dir / "a.rewrite.bin"));
}
