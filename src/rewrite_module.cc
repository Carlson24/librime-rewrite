//
// Copyright RIME Developers
// Distributed under the BSD License
//
#include <rime/common.h>
#include <rime/component.h>
#include <rime/registry.h>
#include <rime/service.h>
#include <rime_api.h>

#include "rewrite_compiler.h"
#include "rewrite_deploy_task.h"
#include "rewriter.h"

using namespace rime;

namespace {

Bool RewriteDeployProvider(void* /*context*/) {
  RimeApi* api = rime_get_api();
  if (!api || !RIME_API_AVAILABLE(api, schedule_task)) {
    LOG(ERROR) << "rewrite plugin requires RimeApi::schedule_task.";
    return False;
  }
  return api->schedule_task("rewrite_update");
}

Bool RewriteSchemaProvider(void* /*context*/, const char* schema_id) {
  if (!schema_id || !*schema_id) {
    LOG(ERROR) << "rewrite schema provider received an empty schema id.";
    return False;
  }
  return Bool(CompileRewriteSchema(&Service::instance().deployer(), schema_id));
}

void RegisterDeployProviders() {
  RimeApi* api = rime_get_api();
  if (!api) {
    LOG(ERROR) << "rewrite plugin cannot access RimeApi.";
    return;
  }
  if (!RIME_API_AVAILABLE(api, add_deploy_task_provider)) {
    LOG(ERROR) << "rewrite plugin requires RimeApi::add_deploy_task_provider.";
  } else if (!api->add_deploy_task_provider(RewriteDeployProvider, nullptr)) {
    LOG(ERROR) << "cannot register rewrite deploy task provider.";
  }
  if (!RIME_API_AVAILABLE(api, add_schema_update_provider)) {
    LOG(ERROR) << "rewrite plugin requires "
                  "RimeApi::add_schema_update_provider.";
  } else if (!api->add_schema_update_provider(RewriteSchemaProvider, nullptr)) {
    LOG(ERROR) << "cannot register rewrite schema update provider.";
  }
}

}  // namespace

static void rime_rewrite_initialize() {
  Registry& registry = Registry::instance();
  registry.Register("rewriter", new RewriterComponent);
  registry.Register("rewrite_update", new Component<RewriteUpdateTask>);
  RegisterDeployProviders();
}

static void rime_rewrite_finalize() {}

RIME_REGISTER_MODULE(rewrite)
