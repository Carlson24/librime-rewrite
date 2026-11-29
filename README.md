# rewrite 插件

`rewrite` 使用普通 UTF-8 TSV 键值数据生成命名重写资源，并在候选阶段提供
`rewriter` 滤镜。它不依赖 OpenCC，也不会替换或移除现有的 `simplifier`、
`opencc` 与 `librime-lua`。

## 配置

只支持旧式内联写法。滤镜必须带 namespace：

```yaml
engine:
  filters:
    - rewriter@emoji

emoji:
  option: emoji
  mode: derive
  files:
    - data/emoji.txt
```

不带 `@` 的 `rewriter` 是配置错误：

```yaml
engine:
  filters:
    - rewriter          # 错误
```

### 数据文件

每行一个条目：

```text
键<TAB>值
```

- 支持 `#` 注释行；
- 支持 UTF-8 BOM 与 CRLF；
- 空行忽略；
- 单行最大 16 MiB；
- 文件路径必须是 user/shared data 目录下的相对路径；
- 不允许绝对路径、`..` 或逃逸数据目录的 symlink。

### 可选字段

```yaml
emoji:
  option: emoji              # 开关名；也可以写 true 表示始终启用
  mode: derive               # derive / replace / comment / abbrev
  enable_sentence: false     # 对整句连续应用重写
  key_xlit: "jys>597"        # 编译时对 key 做 xlit 转换
  comment_source: text       # none / text / inherit
  comment_template: "〔%s〕"
  candidate_type: preserve   # preserve 表示沿用原候选类型
  excluded_types: [user_phrase]
  promote_on_types: [table]
  insert_position: 1
  insert_count: 1
```

### 预设

```yaml
emoji:
  preset: s2t
```

预设从共享数据目录读取：

```text
<shared_data_dir>/rewriter/presets.yaml
```

格式：

```yaml
version: 1
presets:
  s2t:
    - base
    - regional
stages:
  base:
    files: [s2t_base.txt]
  regional:
    files: [s2t_regional.txt]
```

`preset` 不能与 `key_xlit` 同时使用。

## 存储与部署

每个 namespace 生成一个独立资源：

```text
<staging_dir>/<namespace>.rewrite.bin
```

运行时优先读取 `staging_dir`，不存在时回退 `prebuilt_data_dir`。

部署有两个入口：

- 维护部署：核心部署任务结束后执行 `rewrite_update`，批量编译所有 active
  schema；
- 单 schema 更新：`deploy_schema` / `prebuild` 成功后，通过核心 schema 更新
  provider 编译该 schema。

任一已声明 rewrite 资源出现以下问题时，本次部署失败：

- 裸 `rewriter`；
- namespace 为空或非法；
- `files` / `preset` 缺失或同时配置；
- 源文件缺失、格式错误或路径逃逸；
- 不同 schema 使用同名资源但内容不同；
- 构建或安装失败。

资源先构建到临时文件，全部成功后才统一替换。替换失败会恢复旧资源，因此失败
部署不会留下半套新数据。

## 运行时

候选阶段由 `rewriter` 滤镜执行：

- `derive`：保留原候选，并追加重写候选；
- `replace`：用重写候选替换原候选；
- `comment`：保留原候选，把重写结果写入 comment；
- `abbrev`：在输入区间内注入重写候选。

## 构建

插件由顶层 `plugins/` 自动发现：

```bash
cmake -S . -B build -DBUILD_TEST=ON -DBUILD_MERGED_PLUGINS=ON
cmake --build build -j
ctest --test-dir build --output-on-failure
```
