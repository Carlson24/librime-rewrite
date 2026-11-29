//
// Copyright RIME Developers
// Distributed under the BSD License
//
#ifndef RIME_REWRITE_DEPLOY_TASK_H_
#define RIME_REWRITE_DEPLOY_TASK_H_

#include <rime/deployer.h>

namespace rime {

class RewriteUpdateTask : public DeploymentTask {
 public:
  explicit RewriteUpdateTask(TaskInitializer = {}) {}
  bool Run(Deployer* deployer) override;
};

}  // namespace rime

#endif  // RIME_REWRITE_DEPLOY_TASK_H_
