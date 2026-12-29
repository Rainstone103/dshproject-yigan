# C++ 模型（WASM）

来源：`AI-cpp-beating2.7` 分支 `ai-cpp-arena/bots/round3-2.7.0/`，使用 Emscripten 编译为单文件 WASM。

| 文件 | 模型 | 源文件 |
|---|---|---|
| `deepseek.js` | DeepSeek-C++ 2.7 high | `Deepseek v4.1 flash high（workbuddy→official）--270.cpp` |
| `deepseek-low.js` | DeepSeek-C++ 2.7 low | `Deepseek v4.1 flash low --270.cpp` |
| `minimax.js` | MiniMax-C++ 2.7 low | `MiniMax M4 low --270.cpp` |
| `doubao.js` | Doubao-C++ 2.7 | `Doubao Seed 2.1 Turbo --270.cpp` |
| `hy4.js` | HY4-C++ 2.7 | `HY4 Max --270.cpp` |
| `mimo.js` | MiMo-C++ 2.7 low | `Mimo V2.6 flash low --270.cpp` |
| `step5.js` | STEP5-C++ 2.7 low | `STEP5 low --270.cpp` |
| `glm.js` | GLM-C++ 5.4 low | `GLM5.4 low --270.cpp` |
| `gpt-astra.js` | GPT-6.3 Astra-C++ 2.7 low | `GPT6.3Astra Low --270.cpp` |
| `gpt-astra-new.js` | GPT-6.3 Astra-C++ 2.7 low 兜底（座位列表隐藏） | `GPT6.3Astra Low NEW_NO_MATCH--270.cpp` |
| `freeball-minimax.js` | MiniMax M3.1 C++ 自由球摆位（LLM 工具，隐藏） | Btoy 分支 `freeball/minimax-m3.1-freeball.cpp` |
| `doubao-2.2.js` | Doubao Seed 2.2 Turbo-C++ 2.7 high | `Doubao Seed 2.2 Turbo High --270.cpp` |
| `doubao-code.js` | Doubao SeedCode-C++ 2.7 high | `Doubao SeedCode high --270.cpp` |
| `gpt6-luna.js` | GPT6 Luna-C++ 2.7 medium | `GPT6Luna Midium --270.cpp` |
| `gemini4.js` | Gemini 4 Hydrogen-C++ 2.7 low | `Genimi 4 Hydroden Low --270.cpp` |
| `kimi.js` | Kimi K3.2 Flash-C++ 2.7 high | `Kimi K3.2 Flash High --270.cpp` |
| `qwen4.js` | Qwen4 Max-C++ 2.7 low | `qwen4Max Low --270.cpp` |
| `claude55.js` | Claude Haiku 5.5-C++ 2.7 | `CLAUDE Haiku 5.5 --270.cpp` |
| `claude55-relay.js` | Claude Haiku 5.5 老版（中转站，隐藏兜底） | `CLAUDE Haiku 5.5 （中转站...）.cpp` |
| `muse13.js` | Muse Spark 1.3-C++ 2.7 | `Muse Spark1.3 --270.cpp` |
| `minimax27.js` | MiniMax M2.7-C++ 2.7 | `MiniMax M2.7 --270.cpp` |
| `doubao-code-new.js` | Doubao SeedCode 2.7 new-C++ 2.7 high | `Doubao SeedCode high NEW_NO_MATCH--270.cpp` |
| `ernie55.js` | Baidu Ernie 5.5 Flash Preview-C++ 2.7 | `Baidu Ernie 5.5 flash （preview）--270.cpp` |
| `gpt62sol.js` | GPT6.2 Sol-C++ 2.7 high | `GPT6.2Sol high --270.cpp` |
| `gemini4-helium.js` | Gemini 4 Helium-C++ 2.7 | `Genimi 4 Helium --270.cpp` |
| `gemini4-neon.js` | Gemini 4 Neon-C++ 2.7 | `Genimi 4 Neon --270.cpp` |
| `hy41.js` | HY4.1 High-C++ 2.7 | `HY4.1 High --270.cpp` |
| `grok47.js` | Grok 4.7-C++ 2.7 | `Grok 4.7.cpp` |
| `qwen37.js` | Qwen3.7 Flash-C++ 2.7 | `Qwen3.7Flash --270.cpp` |
| `qwen38.js` | Qwen3.8 Flash-C++ 2.7 high | `Qwen3.8Flash high --270.cpp` |
| `workbuddy-fast.js` | WorkbuddyGlobal AutoFast-C++ 2.7 | `WorkbuddyGlobal-autoFast --270.cpp` |
| `workbuddy-max.js` | WorkbuddyGlobal AutoMax-C++ 2.7（半成品） | `WorkbuddyGlobal-autoMax（halftime_NoMatch） --270.cpp` |
| `qwen.js` | Qwen-C++ 1.0（旧版保留） | `AI-cpp-beating` 旧版 |
| `glm53flash.js` | GLM5.3 Flash-C++ 2.7 | `GLM5.3flash.cpp` |
| `kimi-k2.7-code.js` | Kimi K2.7 Code-C++ 2.7 | `Kimi K2.7 code.cpp` |
| `mimo-v2.6-pro-high.js` | MiMo V2.6 Pro high-C++ 2.7 | `mimo V2.6 Pro high.cpp` |
| `deepseek-v4.1-flash-1017-xhigh.js` | DeepSeek V4.1 Flash 1017 xhigh-C++ 2.7 | `Deepseek v4.1 flash 1017 xhigh.cpp` |
| `minimax31flash.js` | MiniMax M3.1 Flash-C++ 2.7 | `Minimax M3.1 flash.cpp` |

编译命令（示例）：

```bash
em++ -O2 -std=c++17 -Iengine -D'__declspec(x)=' bot.cpp \
  -o web/bots/name.js -sMODULARIZE=1 -sEXPORT_NAME=createXxxBot \
  -sSINGLE_FILE=1 -sALLOW_MEMORY_GROWTH=1 \
  -sEXPORTED_FUNCTIONS='["_yigan_decide","_malloc","_free"]' \
  -sEXPORTED_RUNTIME_METHODS='["ccall","cwrap","UTF8ToString"]'
```

这些模型直接作为可选 AI，无需 API Key。
