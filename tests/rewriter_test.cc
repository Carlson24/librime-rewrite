//
// Copyright RIME Developers
// Distributed under the BSD License
//
#include <gtest/gtest.h>

#include <filesystem>
#include <vector>

#include <rime/candidate.h>
#include <rime/config.h>
#include <rime/deployer.h>
#include <rime/engine.h>
#include <rime/filter.h>
#include <rime/schema.h>
#include <rime/service.h>
#include <rime/ticket.h>
#include <rime/translation.h>

#include "rewriter.h"
#include "rewrite_store.h"

using namespace rime;

namespace {

namespace fs = std::filesystem;

class RewriterTest : public ::testing::Test {
 protected:
  void SetUp() override {
    resource_name_ = "rewriter_filter_test";
    resource_file_ = Service::instance().deployer().staging_dir /
                     RewriteStore::FileName(resource_name_);
    std::error_code ec;
    fs::remove(resource_file_, ec);
    ASSERT_TRUE(RewriteStore::Build(
        resource_file_, {{1, 1}}, [](size_t, RewriteStageData* data) {
          data->entries = {{"甲", "乙", ""}, {"甲", "丙", ""}};
          return true;
        }));
    RewriteResource::ReleaseForDeployment();
    engine_.reset(Engine::Create());
  }

  void TearDown() override {
    engine_.reset();
    RewriteResource::ReleaseForDeployment();
    std::error_code ec;
    fs::remove(resource_file_, ec);
  }

  the<Config> MakeConfig(const string& option, const string& mode) {
    the<Config> config(new Config);
    auto filters = New<ConfigList>();
    filters->Append(New<ConfigValue>("rewriter@" + resource_name_));
    config->SetItem("engine/filters", filters);
    config->SetString(resource_name_ + "/option", option);
    config->SetString(resource_name_ + "/mode", mode);
    return config;
  }

  vector<string> Apply(const string& option, const string& mode) {
    auto config = MakeConfig(option, mode);
    engine_->ApplySchema(new Schema("rewriter_filter_test", config.release()));
    Ticket ticket(engine_.get(), "filter", "rewriter@" + resource_name_);
    Rewriter rewriter(ticket);

    auto translation = New<FifoTranslation>();
    translation->Append(
        New<SimpleCandidate>("test", 0, 1, "甲", "original", "jia"));
    auto filtered = rewriter.Apply(translation, nullptr);
    vector<string> texts;
    while (filtered && !filtered->exhausted()) {
      auto candidate = filtered->Peek();
      if (!candidate) {
        break;
      }
      texts.push_back(candidate->text());
      filtered->Next();
    }
    return texts;
  }

  string resource_name_;
  path resource_file_;
  the<Engine> engine_;
};

}  // namespace

TEST(RewriteModuleTest, RegistersComponents) {
  EXPECT_TRUE(Filter::Require("rewriter") != nullptr);
  EXPECT_TRUE(DeploymentTask::Require("rewrite_update") != nullptr);
}

TEST_F(RewriterTest, DeriveAddsRewrittenCandidates) {
  EXPECT_EQ((vector<string>{"甲", "乙", "丙"}), Apply("true", "derive"));
}

TEST_F(RewriterTest, ReplaceReplacesOriginal) {
  EXPECT_EQ((vector<string>{"乙", "丙"}), Apply("true", "replace"));
}

TEST_F(RewriterTest, OptionGatesRewriter) {
  EXPECT_EQ((vector<string>{"甲"}), Apply("filter_option", "derive"));
}

TEST_F(RewriterTest, CommentModeAddsComment) {
  auto config = MakeConfig("true", "comment");
  config->SetString(resource_name_ + "/comment_template", "〔%s〕");
  engine_->ApplySchema(new Schema("rewriter_filter_test", config.release()));
  Ticket ticket(engine_.get(), "filter", "rewriter@" + resource_name_);
  Rewriter rewriter(ticket);

  auto translation = New<FifoTranslation>();
  translation->Append(New<SimpleCandidate>("test", 0, 1, "甲"));
  auto filtered = rewriter.Apply(translation, nullptr);
  ASSERT_TRUE(filtered);
  auto candidate = filtered->Peek();
  ASSERT_TRUE(candidate);
  EXPECT_EQ("甲", candidate->text());
  EXPECT_EQ("〔乙 丙〕", candidate->comment());
}
