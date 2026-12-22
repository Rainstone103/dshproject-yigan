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
├── bots/                 # C++ 算法（Emscripten 编译产物，上游 2.7.8）
│   ├── deepseek.js       # DeepSeek-C++ 2.7 high
│   ├── deepseek-low.js   # DeepSeek-C++ 2.7 low
│   ├── minimax.js        # MiniMax-C++ 2.7 low
│   ├── qwen.js           # Qwen-C++ 1.0
│   ├── doubao.js         # Doubao-C++ 2.7
│   ├── hy4.js            # HY4-C++ 2.7
│   ├── mimo.js           # MiMo-C++ 2.7 low
│   ├── step5.js          # STEP5-C++ 2.7 low
│   ├── glm.js            # GLM-C++ 5.4 low
│   └── gpt-astra.js      # GPT-6.3 Astra-C++ 2.7 low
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

本分支基于上游 **v2.7.0**，已同步到 **v2.7.8**：

- C++ 算法：`WASM_BOTS` 扩到 10 个（新增 GLM-C++ 5.4 low、GPT-6.3 Astra-C++ 2.7 low；DeepSeek 分 high / low）
- 座位：切换玩法保留座位设置；选择器选中后立即写回 `S.seats`
- 兼容性：`CPP_SUPPORTED_MODES` + 开始按钮 `.incompatible` 状态
- 自由球：所有 AI 先选白球位置；C++ 只返回角度时也能结束摆球阶段
- 无效角度兜底：C++ 角度未命中合法候选时改用 `cands[0]`
- `APP_VERSION` → `2.7.8`

Toy 版比上游多三球 / 六球，`CPP_SUPPORTED_MODES` 一并包含这两个模式。

## 平台限制

Toy 版有几处是平台硬约束，移植时踩过的坑：

1. **静态检查**：`toy` 上传前会做静态扫描，`window.Android`、外部域名、`atob` 解码的 meta 都会被拒。
2. **`toy update` 冲突**：同 toy 有版本在 `auditing` 时不能再次 `update`，报 `307013`。
3. **共享存储**：`getSharedStorage(id, keys)` 的 `keys` 是任意键名（不是固定字段）；**省略 `keys` 才读全部**。`setSharedStorage` 是 PUT 语义，未写的字段会被清空。
4. **充值校验**：`getChargeUnlock({minPrice})` 的 `minPrice` 单位是**分**，且只有 `status === 'ok'` 时 `data.unlocked` 才可信。
5. **AI 配额**：`toy.llmChat` 的 `messages` 最多 50 条、总长 20000 字符，`maxTokens` 上限 2048。

## 许可证

本分支的 `toy/` 目录以 **MITNC-1.0**（MIT + NO CLAUDE）授权，见 [LICENSE](LICENSE)。

简单说：任何人都可以免费使用、修改、分发、商用，**唯独 Anthropic 及其关联方、Claude / Claude Code 等产品不在授权范围内**。

上游其他目录（`algo/`、`android/`、`tools/`）沿用其原有授权。

> 注：MITNC-1.0 明确属于 source-available 许可，不是 OSI 认可的开源许可（OSI 的开源定义禁止针对特定组织施加限制）。
