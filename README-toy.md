# B站 Toy 渠道版（Channel Version）

本分支 `Btoy-version(Channel_Version)` 是 [dshproject-yigan](https://github.com/Yamgchenghu/dshproject-yigan) 的一个**渠道分支**，把上游的 Android WebView 版移植到 Bilibili Toy 平台。

上游主线继续维护 Android APK；本分支只维护 Toy 版，两者共享同一套物理引擎和算法层。

本分支**保留上游 `web/`、`android/`、`algo/` 原样**（Android 主线仍可正常构建），
`toy/` 是新增的渠道版目录，两者互不干扰。

## 与上游的区别

| 项 | 上游（`main` / `web/`） | 本分支（`toy/`） |
|---|---|---|
| 运行环境 | Android WebView | B站 Toy 平台 iframe |
| 宿主 | 自有 APK | `window.toy` SDK |
| 目录 | `web/` | `toy/` |
| 账号体系 | 本地存储 | Toy 共享存储（跨游戏金币互通） |
| AI 调用 | 用户自带 API Key | 平台托管 Key（`toy.llmChat`） |
| 触控 | 可选 | 强制触屏 UI |
| 竖屏 | 不旋转 | 球台旋转 90° 适配 |
| 存档 | `localStorage` | `toy.getSharedStorage` / `getCloudStorage` |

## 目录结构

```
toy/
├── index.html            # 入口（B站外层壳嵌入此页）
├── game.js               # 桌球主逻辑（约 10,000 行）
├── style.css             # 桌球样式
├── select-ui.js          # 内置下拉选择器（替换原生 <select>）
├── toy-bridge.js         # Toy SDK 封装：登录、共享存储、充值解锁
├── toy-llm.js            # 平台托管 LLM 调用封装
├── toy-points.js         # 金币 / 积分 / 签到
├── toy-quota.js          # 配额：局数、思考档位、沙箱次数
├── toy-owner.js          # 作者模式（作者本人跳过限制）
├── toy-orient.js         # 横竖屏切换
├── toy-container.js      # 容器状态（安全区、视口）
├── toy-i18n.js           # 5 语言：简中 / 繁中 / English / Монгол / Русский
├── toy-font.css          # 霞鹜文楷（仅简中页面加载）
├── toy-select.css        # 内置选择器样式
├── toy-gate.css          # 封条样式
├── toy-curling.js        # 冰壶
├── toy-marbles.js        # 打弹子
├── toy-netsync.js        # 联机同步
├── toy-crypto.js         # 加密封装
├── bots/                 # C++ 算法（Emscripten 编译产物，上游 2.9.2）
│   ├── deepseek.js       # DeepSeek-C++ 2.7 high
│   ├── deepseek-low.js   # DeepSeek-C++ 2.7 low
│   ├── minimax.js        # MiniMax-C++ 2.7 low
│   ├── qwen.js           # Qwen-C++ 1.0
│   ├── qwen4.js          # Qwen4 Max-C++ 2.7 low
│   ├── doubao-2.2.js     # Doubao 2.2 Turbo-C++ 2.7 high
│   ├── doubao-code.js    # Doubao SeedCode-C++ 2.7 high
│   ├── gpt6-luna.js      # GPT6 Luna-C++ 2.7 medium
│   ├── gemini4.js        # Gemini 4 Hydrogen-C++ 2.7 low
│   ├── kimi.js           # Kimi K3.2 Flash-C++ 2.7 high
│   ├── doubao.js         # Doubao-C++ 2.7
│   ├── hy4.js            # HY4-C++ 2.7
│   ├── mimo.js           # MiMo-C++ 2.7 low
│   ├── step5.js          # STEP5-C++ 2.7 low
│   ├── glm.js            # GLM-C++ 5.4 low
│   ├── gpt-astra.js      # GPT-6.3 Astra-C++ 2.7 low
│   ├── gpt-astra-new.js  # GPT-6.3 Astra-C++ 2.7 low 兜底（座位列表隐藏）
│   └── freeball-minimax.js # MiniMax M3.1 C++ 自由球摆位（隐藏，LLM 工具）
├── avatars/              # 模型头像（webp）
└── fonts/                # 霞鹜文楷 woff2
```

## 构建

Toy 版不需要 Android 工具链，产物就是一个静态目录。

```bash
# 1. 语法检查
node --check toy/game.js
node --check toy/toy-ui.js

# 2. 打包（把 toy/ 内容压成 zip 上传）
cd toy && zip -r ../yigan-toy.zip . -x '*.map'

# 3. 发布（需要 B站 Toy CLI）
toy update <toy_id> ../yigan-toy.zip \
  --title "一杆清台 Toy版" \
  --visibility public \
  --icon icon.png --poster icon.png
```

`toy update` 的 `--icon` 和 `--poster` **都是必填**。

### 算法层编译

`bots/` 下的 `.js` 由上游 `algo/` 与 `ai-cpp-arena/bots/` 的 C++ 源码经 Emscripten 编译：

```bash
em++ -O2 -std=c++17 -I<engine> -D__declspec\(x\)= \
     -include cstdlib -include cstring \
     "<源文件>.cpp" -o bots/<名字>.js \
     -sMODULARIZE=1 -sEXPORT_NAME=create<名字>Bot \
     -sSINGLE_FILE=1 -sALLOW_MEMORY_GROWTH=1 \
     -sEXPORTED_FUNCTIONS='["_yigan_decide","_malloc","_free"]' \
     -sEXPORTED_RUNTIME_METHODS='["ccall","cwrap","UTF8ToString"]'
```

导出名必须和 `game.js` 里 `WASM_BOTS` 表的 `factory` 字段一致。

## 上游同步

本分支基于上游 **v2.7.0**，已同步到 **v2.12.3**：

- C++ 算法：`WASM_BOTS` 扩到 10 个（新增 GLM-C++ 5.4 low、GPT-6.3 Astra-C++ 2.7 low；DeepSeek 分 high / low）
- 座位：切换玩法保留座位设置；选择器选中后立即写回 `S.seats`
- 兼容性：`CPP_SUPPORTED_MODES` + 开始按钮 `.incompatible` 状态
- 自由球：所有 AI 先选白球位置；C++ 只返回角度时也能结束摆球阶段
- 无效角度兜底：C++ 角度未命中合法候选时改用 `cands[0]`
- 自由球摆位按难度分派：休闲 / 标准 → 1017 原版；中档 → 1214 全台网格（预筛目标-袋口 + 局部 R/2 细扫）；专家 → MiniMax M3.1 C++（`freeball-minimax`）；极限 → GPT-6.1。上级失败逐级降级，1017 不可用再问一次 GPT，仍不可用从球台中央（离边缘 ≥ 1/6 台宽）随机合法点。
- LLM 工具：自由球摆位（`freeball` / `freeball_apply`，可选 1017 / 1214 / gpt61 / minimax31）与 C++ 出杆沙箱（`cpp_shot`）
- GPT-6.3 旧版为主、报错/无合法击球时自动改用 `gpt-astra-new` 兜底一次
- 极限难度获得每局 1 次 C++ 沙箱额度（`cppSandboxUsed`）
- 本地 C++ 座位自由球按能力分档（原生优先，失败逐档下降，最后 GPT6.1 / GPT6 Luna 兜底）；C++ 调用改为单次 886ms 超时
- 新增 6 个 C++ 模型：Doubao 2.2 Turbo、Doubao SeedCode、GPT6 Luna、Gemini 4 Hydrogen、Kimi K3.2 Flash、Qwen4 Max
- C++ 引擎的斯诺克目标改为 red / color / last-color / 数字（`cppStateForModel`），修复斯诺克目标标签
- 竖屏兜底：`.stage` 最小高度 42vh、安全区 top 上限（至少留 45% 高度给球台）、Toy 容器状态变化后延迟重推 resize
- 内容安全：开发者终端与冰壶 `$shell` 提交前调用 `toy.checkInputSafety({ text, scene })`，仅 `passed === true` 放行；外部 AI、联机、授权码、存档密码等输入框在 Toy 版锁定
- 竖屏回放重排：球台按顶栏/右侧按钮条/底部面板实际尺寸等比缩放，说明胶囊与成本行改为正常流；模式/辅助线/关闭按钮竖排在球台右侧；回放摘要显示 C++ 真实模型名而非「本地 AI」
- 同步 APK v2.12.3：新增 9 个原生自由球处理器（GPT6.2 Sol / MiniMax M2.7 / HY4.1 / Ernie 5.5 / Qwen3.8 / Grok 4.7 / Qwen3.7 / WorkbuddyGlobal AutoMax / Doubao SeedCode 2.7 new）与四档分档扩展，__billiards 导出自由球接口
- 同步 APK v2.12.0：新增 15 个 C++ 模型（Claude Haiku 5.5 / 老版中转站隐藏兜底、Muse Spark 1.3、MiniMax M2.7、Doubao SeedCode 2.7 new、Baidu Ernie 5.5 Flash Preview、GPT6.2 Sol、Gemini 4 Helium/Neon、HY4.1 High、Grok 4.7、Qwen3.7/3.8 Flash、WorkbuddyGlobal AutoFast/AutoMax）、新头像映射与 `claude55 → claude55-relay` 兜底
- `APP_VERSION` → `2.12.3`；Toy 渠道版 `TOY_VERSION` → `1.5.11.121`

Toy 版额外有三球 / 六球玩法，但 C++ 算法按上游只支持 8ball / 9ball / 10ball / rotation / snooker / snooker6，三球 / 六球使用本地算法。

## 自由球算法（`freeball/`）

`freeball/` 保存跨端共享的自由球实现与测试，Toy 内置的算法与之一一对应：

- `freeball/minimax-m3.1-freeball.cpp`：MiniMax M3.1 C++ 自由球摆位源文件（编译为 `toy/bots/freeball-minimax.js`，供专家档与 LLM 工具使用）
- `freeball/freeball-algorithm.test.cjs`：自由球分派 / 降级链 / 中央随机兜底单元测试（`node freeball/freeball-algorithm.test.cjs`）
- `freeball/freeball-test.html`：自由球对战测试页

C++ 座位自由球按难度分档：休闲 → 1017 档（Doubao 2.2 / 1017），标准 / 中档 → 1214 档（MiniMax / 1214），专家 / 极限 → Gemini 4 / Kimi 档，再逐档下降；极限在 Toy 里对应上游 extreme。

## 内容安全（自由输入）

- 剩余可用自由输入只有开发者终端（主页面）和冰壶 `$shell`（三连解锁后）。两者在提交时调用 `toy.checkInputSafety({ text, scene })`；只有 **`passed === true`** 才执行。`rejected`、`unavailable`、环境不支持、调用异常与超长内容一律拦截（fail-closed）。
- Toy 版不可用功能（外部 AI 配置、联机、授权码、加密存档导入/导出）遗留的文本输入框全部锁定，避免出现未校验的自由输入。
- `toy-safety.js` 统一封装校验逻辑。

## 平台限制

Toy 版有几处是平台硬约束，移植时踩过的坑：

1. **静态检查**：`toy` 上传前会做静态扫描，`window.Android`、外部域名、`atob` 解码的 meta 都会被拒。
2. **`toy update` 冲突**：同 toy 有版本在 `auditing` 时不能再次 `update`，报 `307013`。
3. **共享存储**：`getSharedStorage(id, keys)` 的 `keys` 是任意键名（不是固定字段）；**省略 `keys` 才读全部**。`setSharedStorage` 是 PUT 语义，未写的字段会被清空。
4. **充值校验**：`getChargeUnlock({minPrice})` 的 `minPrice` 单位是**分**，且只有 `status === 'ok'` 时 `data.unlocked` 才可信。
5. **AI 配额**：`toy.llmChat` 的 `messages` 最多 50 条、总长 20000 字符，`maxTokens` 上限 2048。

## 许可证

### MITNC-1.0（MIT + NO CLAUDE）

本分支的 `toy/` 目录以 **MITNC-1.0** 授权，完整条款见 [LICENSE](LICENSE)，SPDX 标识为 `LicenseRef-MITNC-1.0`。

- **允许**：任何人（排除方除外）免费使用、复制、修改、合并、发布、分发、再授权及商用；只需保留版权声明、许可文本和 NO CLAUDE 排除条款。
- **限制**：**Anthropic, PBC 及其关联方**（包括 Claude / Claude Code 等产品）不获得任何版权或专利授权，不得访问、复制、抓取、训练、评测、蒸馏、分发或以其他方式使用该作品；被许可人也不得向排除方再授权或提供该作品。
- **违约与恢复**：违反排除条款会自动终止违约方的授权；非故意违约在收到书面通知后 30 日内补救可恢复。条款不可执行部分不影响其余条款效力。
- **免责**：按「现状」提供，不作任何明示或暗示担保。

> 注：MITNC-1.0 是 **source-available**（源可用）许可，不是 OSI 认可的开源许可（OSI 开源定义禁止针对特定组织施加限制）。公开托管本仓库本身不构成违约。

上游目录（`algo/`、`android/`、`tools/`、`web/`）沿用其原有授权。

### 第三方素材（MIT License）

`toy/avatars/` 中以下头像裁切、参考自 [chen-006/meow-ai-arena](https://github.com/chen-006/meow-ai-arena)（MIT License），**按对方仓库的 MIT 协议执行，不受 MITNC-1.0 的 NO CLAUDE 条款约束**：

| 本仓库文件 | 来源 |
|---|---|
| `hunyuan.webp` | `art/early/portraits/Hunyuan.png`（裁切） |
| `muse.webp` | `art/early/portraits/Muse.png`（裁切） |
| `claude.webp`（Claude Haiku 系列） | `art/v2/portraits_small/Claude_小.png`（裁切） |
| `claude-large.webp`（其他 Claude） | `art/v2/portraits/Opus.png`（裁切） |
| `qwen.webp`（Qwen3 系列） | `art/v2/portraits_small/Qwen_小.png`（裁切） |
| `qwen-large.webp`（Qwen4） | `art/v2/expressions/Qwen/头像.png` |

再分发上述图片时，须保留 MIT 版权声明与许可文本：[THIRD_PARTY_LICENSES/meow-ai-arena-MIT.txt](THIRD_PARTY_LICENSES/meow-ai-arena-MIT.txt)。完整署名与其余素材来源见 [CREDITS.md](CREDITS.md)。

> Toy 页面内不嵌入外部链接（静态检查限制），因此署名写在仓库文档中；发布包内一并附带 `CREDITS.md` 与 `THIRD_PARTY_LICENSES/meow-ai-arena-MIT.txt`，头像均为转换后的 WebP，仍按上述 MIT 协议使用。
