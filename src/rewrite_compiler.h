//
// Copyright RIME Developers
// Distributed under the BSD License
//
#ifndef RIME_REWRITE_COMPILER_H_
#define RIME_REWRITE_COMPILER_H_

#include <set>
#include <string>
#include <vector>

#include <rime/common.h>
#include "rewrite_stage.h"

namespace rime {

class Config;
class Deployer;

// Compiles the legacy inline rewriter configuration into independently named
// rewrite resources. One resource is produced for every rewriter@<namespace>.
class RewriteCompiler {
 public:
  explicit RewriteCompiler(Deployer* deployer);
  ~RewriteCompiler();

  // Adds one schema to the current deployment. The same resource name may be
  // referenced by multiple schemas only when their compiled content matches.
  bool CollectSchema(const string& schema_id, Config* config);

  // Checks cross-schema resource conflicts.
  bool Validate() const;

  // Builds every collected resource and removes unreferenced staging files.
  bool BuildAll();

  // Builds resources owned by |schema_id| without removing unrelated files.
  bool BuildForSchema(const string& schema_id);

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;
};

// Deployment entry points used by the module. They enumerate active schemas,
// collect their configuration, and apply one deployment-wide transaction.
bool CompileRewriteWorkspace(Deployer* deployer);
bool CompileRewriteSchema(Deployer* deployer, const string& schema_id);

}  // namespace rime

#endif  // RIME_REWRITE_COMPILER_H_
