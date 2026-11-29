//
// Copyright RIME Developers
// Distributed under the BSD License
//
// Each rewriter@namespace produces one independently named resource.
#include "rewrite_compiler.h"

#include <algorithm>
#include <array>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <string_view>
#include <system_error>
#include <utility>

#include <boost/algorithm/string/predicate.hpp>

#include <rime/algo/algebra.h>
#include <rime/config.h>
#include <rime/deployer.h>
#include "rewrite_internal.h"
#include "rewrite_preset.h"
#include "rewrite_paths.h"
#include "rewrite_store.h"

namespace rime {

namespace {

namespace fs = std::filesystem;

using rewrite_internal::InstallAtomically;
using rewrite_internal::MakeTemporaryPath;
constexpr size_t kMaxSourceLineBytes = 16 * 1024 * 1024;
constexpr uint64_t kFnvOffsetBasis = 1469598103934665603ULL;
constexpr uint64_t kFnvPrime = 1099511628211ULL;
constexpr uint64_t kStageFingerprintContractVersion = 3;
constexpr uint64_t kSecondHashSeed = 0x9e3779b97f4a7c15ULL;

bool PrepareSourceLine(string* line) {
  if (!line) {
    return false;
  }
  if (!line->empty() && line->back() == '\r') {
    line->pop_back();
  }
  if (line->size() >= 3 && static_cast<unsigned char>((*line)[0]) == 0xef &&
      static_cast<unsigned char>((*line)[1]) == 0xbb &&
      static_cast<unsigned char>((*line)[2]) == 0xbf) {
    line->erase(0, 3);
  }

  const size_t first = line->find_first_not_of(" \t");
  return first != string::npos && (*line)[first] != '#';
}

bool ParseFileLine(std::string_view source, string* key, string* value) {
  if (!key || !value) {
    return false;
  }

  const size_t tab = source.find('\t');
  if (tab == std::string_view::npos || tab == 0 || tab + 1 >= source.size()) {
    return false;
  }

  key->assign(source.substr(0, tab));
  value->assign(source.substr(tab + 1));
  return !key->empty() && !value->empty();
}

path ResolveDataFile(Deployer* deployer,
                     const string& section_name,
                     const string& file_name) {
  if (!deployer || !rewrite_paths::ValidRelativeName(file_name)) {
    LOG(ERROR) << "rewriter@" << section_name
               << "/files contains invalid relative path '" << file_name
               << "'.";
    return {};
  }
  // Prefer user resources, then shared resources; do not allow escaping
  // either root via a symlink or an absolute/parent path.
  path resolved =
      rewrite_paths::ExistingFile(deployer->user_data_dir, file_name);
  if (!resolved.empty())
    return resolved;
  resolved = rewrite_paths::ExistingFile(deployer->shared_data_dir, file_name);
  if (!resolved.empty())
    return resolved;
  LOG(ERROR) << "rewriter@" << section_name << " source '" << file_name
             << "' is missing or outside its user/shared data roots.";
  return {};
}

void ReadStringList(Config* config, const string& key, vector<string>* values);

struct RewriteSourceFile {
  string declared_name;
  path resolved_path;
};

struct RewriteSourceSection {
  string name;
  string key_xlit;
  vector<RewriteSourceFile> files;
};

struct RewriteSourceBinding {
  string name;
  vector<RewriteSourceSection> stages;
};

bool ResolveRewriteSources(Config* config,
                           Deployer* deployer,
                           const vector<string>& section_names,
                           vector<RewriteSourceBinding>* bindings) {
  if (!config || !deployer || !bindings) {
    return false;
  }

  bindings->clear();
  bindings->reserve(section_names.size());
  std::unique_ptr<RewritePresetCatalog> presets;
  for (const auto& name : section_names) {
    const string& section_name = name;
    if (!rewrite_paths::ValidRelativeName(name, false) ||
        !config->GetMap(name)) {
      LOG(ERROR) << "invalid rewrite resource '" << name << "'.";
      return false;
    }
    const bool has_files =
        static_cast<bool>(config->GetItem(section_name + "/files"));
    const bool has_preset =
        static_cast<bool>(config->GetItem(section_name + "/preset"));
    if (has_files == has_preset) {
      LOG(ERROR) << "rewriter@" << section_name
                 << " must configure exactly one of /files or /preset.";
      return false;
    }

    RewriteSourceBinding binding;
    binding.name = name;
    if (has_files) {
      vector<string> files;
      ReadStringList(config, section_name + "/files", &files);
      if (files.empty()) {
        LOG(ERROR) << "rewriter@" << section_name << "/files is empty.";
        return false;
      }

      RewriteSourceSection stage;
      stage.name = section_name;
      config->GetString(section_name + "/key_xlit", &stage.key_xlit);
      stage.files.reserve(files.size());
      for (const auto& file_name : files) {
        const path file_path =
            ResolveDataFile(deployer, section_name, file_name);
        if (file_path.empty()) {
          return false;
        }
        stage.files.push_back({file_name, file_path});
      }
      binding.stages.push_back(std::move(stage));
    } else {
      string preset_name;
      if (!config->GetString(section_name + "/preset", &preset_name) ||
          preset_name.empty()) {
        LOG(ERROR) << "rewriter@" << section_name
                   << "/preset must be a non-empty preset name.";
        return false;
      }

      string key_xlit;
      if (config->GetString(section_name + "/key_xlit", &key_xlit) &&
          !key_xlit.empty()) {
        LOG(ERROR) << "rewriter@" << section_name
                   << " cannot combine /preset with /key_xlit.";
        return false;
      }

      if (!presets) {
        presets = std::make_unique<RewritePresetCatalog>(
            deployer->shared_data_dir / "rewriter");
        if (!presets->Load()) {
          return false;
        }
      }
      vector<RewritePresetStage> preset_stages;
      if (!presets->Resolve(preset_name, &preset_stages)) {
        LOG(ERROR) << "rewriter@" << section_name << " cannot resolve preset '"
                   << preset_name << "'.";
        return false;
      }
      binding.stages.reserve(preset_stages.size());
      for (const auto& preset_stage : preset_stages) {
        RewriteSourceSection stage;
        stage.name = preset_stage.name;
        stage.files.reserve(preset_stage.files.size());
        for (const auto& file_path : preset_stage.files) {
          stage.files.push_back({file_path.filename().string(), file_path});
        }
        binding.stages.push_back(std::move(stage));
      }
    }

    if (binding.stages.empty()) {
      return false;
    }
    bindings->push_back(std::move(binding));
  }
  return true;
}

struct StageDescriptor {
  string key_xlit;
  vector<path> files;

  bool operator==(const StageDescriptor& other) const {
    return key_xlit == other.key_xlit && files == other.files;
  }
};

StageDescriptor DescribeStage(const RewriteSourceSection& source) {
  StageDescriptor descriptor;
  descriptor.key_xlit = source.key_xlit;
  descriptor.files.reserve(source.files.size());
  // Stage file lists are small and order is semantic. Linear dedup avoids
  // requiring a hash specialization for rime::path while preserving order.
  for (const auto& file : source.files) {
    if (std::find(descriptor.files.begin(), descriptor.files.end(),
                  file.resolved_path) == descriptor.files.end()) {
      descriptor.files.push_back(file.resolved_path);
    }
  }
  return descriptor;
}

void HashBytes(RewriteStageId* id, const char* data, size_t size) {
  if (!id) {
    return;
  }
  for (size_t i = 0; i < size; ++i) {
    const uint64_t byte = static_cast<unsigned char>(data[i]);
    id->high ^= byte;
    id->high *= kFnvPrime;
    id->low ^= byte + kSecondHashSeed + (id->low << 6) + (id->low >> 2);
    id->low *= 0x9ddfea08eb382d69ULL;
  }
}

void HashU64(RewriteStageId* id, uint64_t value) {
  char bytes[8];
  for (size_t i = 0; i < sizeof(bytes); ++i) {
    bytes[i] = static_cast<char>((value >> (i * 8)) & 0xff);
  }
  HashBytes(id, bytes, sizeof(bytes));
}

void HashString(RewriteStageId* id, const string& value) {
  HashU64(id, value.size());
  HashBytes(id, value.data(), value.size());
}

bool ComputeStageId(const RewriteSourceSection& source,
                    RewriteStageId* stage_id) {
  if (!stage_id) {
    return false;
  }

  RewriteStageId id{kFnvOffsetBasis, kSecondHashSeed};
  HashU64(&id, kStageFingerprintContractVersion);
  HashString(&id, source.key_xlit);

  vector<path> unique_files;
  unique_files.reserve(source.files.size());
  for (const auto& file : source.files) {
    if (std::find(unique_files.begin(), unique_files.end(),
                  file.resolved_path) == unique_files.end()) {
      unique_files.push_back(file.resolved_path);
    }
  }
  HashU64(&id, unique_files.size());

  for (const auto& file_path : unique_files) {
    std::error_code ec;
    const uint64_t file_size = fs::file_size(file_path, ec);
    if (ec) {
      LOG(ERROR) << "rewriter@" << source.name
                 << " cannot read metadata for source '" << file_path
                 << "': " << ec.message()
                 << "; check that the file still exists and is readable.";
      return false;
    }

    // Stage identity follows ordered source bytes and key_xlit semantics.
    HashU64(&id, file_size);
    std::ifstream in(static_cast<const std::filesystem::path&>(file_path),
                     std::ios::binary);
    if (!in) {
      LOG(ERROR) << "rewriter@" << source.name << " cannot open source '"
                 << file_path << "' while computing its shared-stage id.";
      return false;
    }

    std::array<char, 64 * 1024> buffer{};
    while (in) {
      in.read(buffer.data(), buffer.size());
      const std::streamsize size = in.gcount();
      if (size > 0) {
        HashBytes(&id, buffer.data(), static_cast<size_t>(size));
      }
    }
    if (!in.eof()) {
      LOG(ERROR) << "rewriter@" << source.name
                 << " encountered an I/O error while hashing source '"
                 << file_path << "'.";
      return false;
    }
  }

  if (id.empty()) {
    id.low = 1;
  }
  *stage_id = id;
  return true;
}

bool BuildKeyXlit(const string& section_name,
                  const string& key_xlit,
                  Projection* key_xlit_projection) {
  if (!key_xlit_projection || key_xlit.empty()) {
    return false;
  }

  const size_t separator = key_xlit.find('>');
  if (separator == string::npos || separator == 0 ||
      separator + 1 >= key_xlit.size() ||
      key_xlit.find('>', separator + 1) != string::npos) {
    LOG(ERROR) << "rewriter@" << section_name << "/key_xlit='" << key_xlit
               << "' is invalid; expected exactly one non-empty 'from>to' "
                  "mapping, for example 'jys>597'.";
    return false;
  }

  const string from = key_xlit.substr(0, separator);
  const string to = key_xlit.substr(separator + 1);
  const string formula = "xlit/" + from + "/" + to + "/";
  auto rules = New<ConfigList>();
  rules->Append(New<ConfigValue>(formula));
  if (!key_xlit_projection->Load(rules)) {
    LOG(ERROR) << "rewriter@" << section_name << "/key_xlit='" << key_xlit
               << "' could not be compiled as xlit; verify that both sides "
                  "form a valid transliteration mapping.";
    return false;
  }
  return true;
}

bool LoadSourceFile(const string& section_name,
                    const path& file_path,
                    Projection* key_xlit_projection,
                    RewriteStageData* stage) {
  if (!stage) {
    return false;
  }

  std::ifstream in(static_cast<const std::filesystem::path&>(file_path),
                   std::ios::binary);
  if (!in) {
    LOG(ERROR) << "rewriter@" << section_name << " cannot open source '"
               << file_path << "'; check that the file exists and is readable.";
    return false;
  }

  string line;
  size_t line_number = 0;
  while (std::getline(in, line)) {
    ++line_number;
    if (line.size() > kMaxSourceLineBytes) {
      LOG(ERROR) << "rewriter@" << section_name << " source " << file_path
                 << ':' << line_number
                 << " exceeds the 16 MiB per-line limit; split or shorten "
                    "this entry.";
      return false;
    }
    if (!PrepareSourceLine(&line)) {
      continue;
    }

    string key;
    string value;
    if (!ParseFileLine(line, &key, &value)) {
      LOG(ERROR) << "rewriter@" << section_name << " source " << file_path
                 << ':' << line_number
                 << " is malformed; expected non-empty key<TAB>value.";
      return false;
    }

    string preedit;
    if (key_xlit_projection) {
      const string source_key = key;
      key_xlit_projection->Apply(&key);
      if (key.empty()) {
        LOG(ERROR) << "rewriter@" << section_name
                   << "/key_xlit converted source key '" << source_key
                   << "' to an empty key at " << file_path << ':' << line_number
                   << "; adjust key_xlit so every source key remains "
                      "non-empty.";
        return false;
      }
      if (key != source_key) {
        preedit = source_key;
      }
    }

    stage->entries.push_back(
        {std::move(key), std::move(value), std::move(preedit)});
  }

  if (in.bad()) {
    LOG(ERROR) << "rewriter@" << section_name
               << " encountered an I/O error while reading source '"
               << file_path << "'; check file permissions and storage health.";
    return false;
  }
  return true;
}

void ReadStringList(Config* config, const string& key, vector<string>* values) {
  values->clear();
  const auto item = config->GetItem(key);
  if (auto value = As<ConfigValue>(item)) {
    if (!value->str().empty()) {
      values->push_back(value->str());
    }
    return;
  }
  if (auto list = As<ConfigList>(item)) {
    for (size_t i = 0; i < list->size(); ++i) {
      if (auto value = As<ConfigValue>(list->GetAt(i))) {
        if (!value->str().empty()) {
          values->push_back(value->str());
        }
      }
    }
  }
}

bool FindRewriterSections(Config* config, vector<string>* names) {
  if (!config || !names) {
    return false;
  }
  names->clear();
  auto filters = config->GetList("engine/filters");
  if (!filters) {
    return true;
  }

  hash_set<string> seen;
  for (auto it = filters->begin(); it != filters->end(); ++it) {
    auto value = As<ConfigValue>(*it);
    if (auto entry = As<ConfigMap>(*it)) {
      value = entry->GetValue("name");
    }
    if (!value) {
      continue;
    }

    const string& component = value->str();
    string name;
    if (component == "rewriter") {
      LOG(ERROR) << "rewriter must specify a namespace, for example "
                    "'rewriter@emoji'.";
      return false;
    }
    if (boost::starts_with(component, "rewriter@")) {
      name = component.substr(sizeof("rewriter@") - 1);
    } else {
      continue;
    }
    if (name.empty() || !rewrite_paths::ValidRelativeName(name, false)) {
      LOG(ERROR) << "invalid rewriter namespace in '" << component << "'.";
      return false;
    }
    if (seen.insert(name).second) {
      names->push_back(name);
    }
  }
  return true;
}

bool CompileStage(const RewriteSourceSection& source,
                  RewriteStageData* output) {
  if (!output) {
    return false;
  }

  output->entries.clear();

  Projection key_xlit_projection;
  Projection* active_key_xlit = nullptr;
  if (!source.key_xlit.empty()) {
    if (!BuildKeyXlit(source.name, source.key_xlit, &key_xlit_projection)) {
      return false;
    }
    active_key_xlit = &key_xlit_projection;
  }

  // Files listed for one source stage are merged in declared order.
  vector<path> seen_files;
  seen_files.reserve(source.files.size());
  for (const auto& file : source.files) {
    const string& file_name = file.declared_name;
    const path& file_path = file.resolved_path;
    if (std::find(seen_files.begin(), seen_files.end(), file_path) !=
        seen_files.end()) {
      LOG(WARNING) << "rewriter@" << source.name << " lists source '"
                   << file_name
                   << "' more than once; later duplicate is ignored.";
      continue;
    }
    seen_files.push_back(file_path);
    if (!LoadSourceFile(source.name, file_path, active_key_xlit, output)) {
      return false;
    }
  }

  if (output->entries.empty()) {
    LOG(ERROR) << "rewriter@" << source.name
               << " produced no usable entries; check its files for "
                  "non-empty key<TAB>value lines.";
    return false;
  }
  return true;
}

}  // namespace

struct RewriteCompiler::Impl {
  explicit Impl(Deployer* value) : deployer(value) {}

  struct Spec {
    string name;
    vector<RewriteSourceSection> stages;
    vector<RewriteStageId> ids;
    set<string> owners;
  };

  struct CachedStage {
    StageDescriptor descriptor;
    RewriteStageId id;
  };

  struct PendingInstall {
    path temporary;
    path target;
    path backup;
    bool had_old = false;
    bool installed = false;
  };

  Deployer* deployer;
  vector<Spec> specs;
  map<string, size_t> spec_index;
  vector<CachedStage> stage_cache;

  bool ComputeIds(const RewriteSourceBinding& binding,
                  vector<RewriteStageId>* ids) {
    ids->clear();
    ids->reserve(binding.stages.size());
    for (const auto& stage : binding.stages) {
      const StageDescriptor descriptor = DescribeStage(stage);
      const auto cached = std::find_if(
          stage_cache.begin(), stage_cache.end(),
          [&](const auto& item) { return item.descriptor == descriptor; });
      RewriteStageId id;
      if (cached != stage_cache.end()) {
        id = cached->id;
      } else {
        if (!ComputeStageId(stage, &id)) {
          return false;
        }
        stage_cache.push_back({descriptor, id});
      }
      ids->push_back(id);
    }
    return !ids->empty();
  }

  bool BuildResources(bool all, const string& schema_id, bool clean_stale) {
    std::vector<size_t> selected;
    set<string> names;
    for (size_t i = 0; i < specs.size(); ++i) {
      if (all || specs[i].owners.find(schema_id) != specs[i].owners.end()) {
        selected.push_back(i);
        names.insert(specs[i].name);
      }
    }

    if (selected.empty()) {
      if (all && clean_stale) {
        CleanupStale(names);
      }
      return true;
    }

    std::error_code ec;
    fs::create_directories(deployer->staging_dir, ec);
    if (ec) {
      LOG(ERROR) << "cannot create rewrite staging directory '"
                 << deployer->staging_dir << "': " << ec.message();
      return false;
    }

    vector<PendingInstall> pending;
    pending.reserve(selected.size());
    auto remove_temporaries = [&](size_t begin) {
      for (size_t i = begin; i < pending.size(); ++i) {
        std::error_code remove_ec;
        fs::remove(pending[i].temporary, remove_ec);
      }
    };

    for (size_t index : selected) {
      const Spec& spec = specs[index];
      const path target = rewrite_paths::WritableFile(
          deployer->staging_dir, RewriteStore::FileName(spec.name));
      if (target.empty()) {
        LOG(ERROR) << "invalid rewrite output path for '" << spec.name << "'.";
        remove_temporaries(0);
        return false;
      }
      PendingInstall item;
      item.target = target;
      item.temporary = MakeTemporaryPath(target);
      auto load = [&](size_t i, RewriteStageData* data) {
        return CompileStage(spec.stages[i], data);
      };
      if (!RewriteStore::Build(item.temporary, spec.ids, load, false,
                               {target})) {
        LOG(ERROR) << "failed to build rewrite resource '" << spec.name << "'.";
        std::error_code remove_ec;
        fs::remove(item.temporary, remove_ec);
        remove_temporaries(0);
        return false;
      }
      pending.push_back(std::move(item));
    }

    auto rollback = [&](size_t installed_count) {
      for (size_t i = installed_count; i > 0; --i) {
        PendingInstall& item = pending[i - 1];
        std::error_code rollback_ec;
        if (item.installed) {
          fs::remove(item.target, rollback_ec);
          rollback_ec.clear();
          if (item.had_old) {
            fs::rename(item.backup, item.target, rollback_ec);
          }
        }
      }
      remove_temporaries(installed_count);
    };

    for (size_t i = 0; i < pending.size(); ++i) {
      PendingInstall& item = pending[i];
      std::error_code install_ec;
      item.had_old = fs::exists(item.target, install_ec);
      if (install_ec) {
        LOG(ERROR) << "cannot inspect rewrite target '" << item.target << "'.";
        rollback(i);
        return false;
      }
      if (item.had_old) {
        item.backup = MakeTemporaryPath(item.target);
        fs::rename(item.target, item.backup, install_ec);
        if (install_ec) {
          LOG(ERROR) << "cannot back up rewrite target '" << item.target
                     << "': " << install_ec.message();
          rollback(i);
          return false;
        }
      }
      if (!InstallAtomically(item.temporary, item.target, &install_ec)) {
        LOG(ERROR) << "cannot install rewrite resource '" << item.target
                   << "': " << install_ec.message();
        if (item.had_old) {
          std::error_code restore_ec;
          fs::rename(item.backup, item.target, restore_ec);
        }
        rollback(i);
        return false;
      }
      item.installed = true;
    }

    for (auto& item : pending) {
      if (item.had_old) {
        std::error_code remove_ec;
        fs::remove(item.backup, remove_ec);
      }
    }
    if (all && clean_stale) {
      CleanupStale(names);
    }
    return true;
  }

  void CleanupStale(const set<string>& keep) {
    std::error_code ec;
    if (!fs::is_directory(deployer->staging_dir, ec) || ec) {
      return;
    }
    static constexpr char kSuffix[] = ".rewrite.bin";
    constexpr size_t kSuffixLength = sizeof(kSuffix) - 1;
    for (fs::directory_iterator it(deployer->staging_dir), end; it != end;
         ++it) {
      if (!it->is_regular_file(ec) || ec) {
        ec.clear();
        continue;
      }
      const string file_name = path(it->path().filename()).to_utf8_string();
      if (file_name.size() <= kSuffixLength ||
          file_name.compare(file_name.size() - kSuffixLength, kSuffixLength,
                            kSuffix) != 0) {
        continue;
      }
      if (keep.find(file_name.substr(0, file_name.size() - kSuffixLength)) !=
          keep.end()) {
        continue;
      }
      LOG(INFO) << "removing unreferenced rewrite resource '" << it->path()
                << "'.";
      std::error_code remove_ec;
      fs::remove(it->path(), remove_ec);
      if (remove_ec) {
        LOG(WARNING) << "cannot remove stale rewrite resource '" << it->path()
                     << "': " << remove_ec.message();
      }
    }
  }
};

RewriteCompiler::RewriteCompiler(Deployer* deployer)
    : impl_(new Impl(deployer)) {}

RewriteCompiler::~RewriteCompiler() = default;

bool RewriteCompiler::CollectSchema(const string& schema_id, Config* config) {
  if (!impl_->deployer || !config || schema_id.empty()) {
    return false;
  }

  vector<string> names;
  if (!FindRewriterSections(config, &names)) {
    LOG(ERROR) << "schema '" << schema_id << "': invalid rewriter config.";
    return false;
  }
  if (names.empty()) {
    return true;
  }

  vector<RewriteSourceBinding> bindings;
  if (!ResolveRewriteSources(config, impl_->deployer, names, &bindings)) {
    LOG(ERROR) << "schema '" << schema_id
               << "': cannot resolve rewrite sources.";
    return false;
  }

  for (const auto& binding : bindings) {
    vector<RewriteStageId> ids;
    if (!impl_->ComputeIds(binding, &ids)) {
      LOG(ERROR) << "schema '" << schema_id << "': cannot compute rewrite id "
                 << "for '" << binding.name << "'.";
      return false;
    }

    auto found = impl_->spec_index.find(binding.name);
    if (found != impl_->spec_index.end()) {
      Impl::Spec& existing = impl_->specs[found->second];
      if (existing.ids != ids) {
        LOG(ERROR) << "conflicting rewrite resource '" << binding.name
                   << "' in schemas";
        for (const auto& owner : existing.owners) {
          LOG(ERROR) << "  owner: " << owner;
        }
        LOG(ERROR) << "  owner: " << schema_id;
        return false;
      }
      existing.owners.insert(schema_id);
      continue;
    }

    Impl::Spec spec;
    spec.name = binding.name;
    spec.stages = binding.stages;
    spec.ids = std::move(ids);
    spec.owners.insert(schema_id);
    const size_t index = impl_->specs.size();
    impl_->specs.push_back(std::move(spec));
    impl_->spec_index.emplace(binding.name, index);
  }
  return true;
}

bool RewriteCompiler::Validate() const {
  for (const auto& spec : impl_->specs) {
    if (spec.name.empty() || spec.stages.empty() ||
        spec.ids.size() != spec.stages.size() || spec.owners.empty()) {
      LOG(ERROR) << "invalid rewrite resource '" << spec.name << "'.";
      return false;
    }
    for (const auto& id : spec.ids) {
      if (id.empty()) {
        LOG(ERROR) << "empty rewrite stage id for '" << spec.name << "'.";
        return false;
      }
    }
  }
  return true;
}

bool RewriteCompiler::BuildAll() {
  return Validate() && impl_->BuildResources(true, string(), true);
}

bool RewriteCompiler::BuildForSchema(const string& schema_id) {
  return Validate() && impl_->BuildResources(false, schema_id, false);
}

namespace {

struct RewriteReleaseGuard {
  RewriteReleaseGuard() { RewriteResource::ReleaseForDeployment(); }
  ~RewriteReleaseGuard() { RewriteResource::ReleaseForDeployment(); }
};

the<Config> LoadSchemaConfig(const string& schema_id) {
  auto component = Config::Require("schema");
  if (!component) {
    LOG(ERROR) << "schema config component is unavailable.";
    return nullptr;
  }
  return the<Config>(component->Create(schema_id));
}

bool AppendSchemaIds(const string& schema_id,
                     bool required,
                     vector<string>* schema_ids) {
  if (!schema_ids) {
    return false;
  }
  auto found = std::find(schema_ids->begin(), schema_ids->end(), schema_id);
  if (found != schema_ids->end()) {
    return true;
  }
  the<Config> config = LoadSchemaConfig(schema_id);
  if (!config) {
    if (required) {
      LOG(ERROR) << "cannot load schema '" << schema_id
                 << "' while collecting rewrite resources.";
    } else {
      LOG(WARNING) << "cannot load schema '" << schema_id
                   << "' while collecting rewrite resources.";
    }
    return !required;
  }
  schema_ids->push_back(schema_id);
  if (auto dependencies = config->GetList("schema/dependencies")) {
    for (auto it = dependencies->begin(); it != dependencies->end(); ++it) {
      auto value = As<ConfigValue>(*it);
      if (value && !value->str().empty()) {
        AppendSchemaIds(value->str(), false, schema_ids);
      }
    }
  }
  return true;
}

bool GetActiveSchemaIds(Deployer* deployer,
                        bool required,
                        const string& target_schema,
                        vector<string>* schema_ids) {
  schema_ids->clear();

  the<Config> default_config(Config::Require("config")
                                 ? Config::Require("config")->Create("default")
                                 : nullptr);
  if (!default_config) {
    if (required) {
      LOG(ERROR) << "cannot load default config while collecting rewrite "
                    "resources.";
      return false;
    }
    LOG(WARNING) << "default config is unavailable; compiling only schema '"
                 << target_schema << "'.";
    return !target_schema.empty();
  }

  auto schema_list = default_config->GetList("schema_list");
  if (!schema_list) {
    if (required) {
      LOG(ERROR) << "schema list is not defined.";
      return false;
    }
    return !target_schema.empty();
  }

  for (auto it = schema_list->begin(); it != schema_list->end(); ++it) {
    auto item = As<ConfigMap>(*it);
    auto value = item ? item->GetValue("schema") : nullptr;
    if (!value || value->str().empty()) {
      continue;
    }
    if (!AppendSchemaIds(value->str(), required, schema_ids)) {
      return false;
    }
  }
  if (!target_schema.empty() &&
      std::find(schema_ids->begin(), schema_ids->end(), target_schema) ==
          schema_ids->end()) {
    if (!AppendSchemaIds(target_schema, true, schema_ids)) {
      return false;
    }
  }
  return !required || !schema_ids->empty();
}

bool CompileDeployment(Deployer* deployer,
                       bool all,
                       const string& target_schema) {
  if (!deployer) {
    return false;
  }
  RewriteReleaseGuard release_guard;
  vector<string> schema_ids;
  if (!GetActiveSchemaIds(deployer, all, target_schema, &schema_ids)) {
    return false;
  }

  RewriteCompiler compiler(deployer);
  for (const auto& schema_id : schema_ids) {
    the<Config> config = LoadSchemaConfig(schema_id);
    if (!config) {
      if (!all && schema_id != target_schema) {
        LOG(WARNING) << "skipping unavailable schema '" << schema_id
                     << "' during single-schema rewrite compilation.";
        continue;
      }
      LOG(ERROR) << "cannot load schema '" << schema_id
                 << "' for rewrite compilation.";
      return false;
    }
    if (!compiler.CollectSchema(schema_id, config.get())) {
      return false;
    }
  }
  return all ? compiler.BuildAll() : compiler.BuildForSchema(target_schema);
}

}  // namespace

bool CompileRewriteWorkspace(Deployer* deployer) {
  return CompileDeployment(deployer, true, string());
}

bool CompileRewriteSchema(Deployer* deployer, const string& schema_id) {
  if (schema_id.empty()) {
    LOG(ERROR) << "cannot compile rewrite resources without a schema id.";
    return false;
  }
  return CompileDeployment(deployer, false, schema_id);
}

}  // namespace rime
