//
// Copyright RIME Developers
// Distributed under the BSD License
//
#include "rewrite_deploy_task.h"

#include "rewrite_compiler.h"

namespace rime {

bool RewriteUpdateTask::Run(Deployer* deployer) {
  return CompileRewriteWorkspace(deployer);
}

}  // namespace rime
