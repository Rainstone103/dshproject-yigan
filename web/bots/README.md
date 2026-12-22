# C++ 算法（WASM）

来源：仓库 `AI-cpp-beating2.7` 分支 `ai-cpp-arena/bots/round3-2.7.0/`。

全部使用 Emscripten 编译为单文件 WASM：

```bash
em++ -O2 -std=c++17 -I. -include cstdlib -D'__declspec(x)=' algo.cpp \
  -o web/bots/<name>.js -sMODULARIZE=1 -sEXPORT_NAME=<createXxxBot> \
  -sSINGLE_FILE=1 -sALLOW_MEMORY_GROWTH=1 \
  -sEXPORTED_FUNCTIONS='["_yigan_decide","_malloc","_free"]' \
  -sEXPORTED_RUNTIME_METHODS='["ccall","cwrap","UTF8ToString"]'
```

`-include cstdlib` 是必需的：引擎头文件用了 `std::atoi` / `std::atof`，
MSVC 会间接引入，Emscripten 的 libc++ 不会。

## 当前内置 10 个

| 键 | 名称 | 文件 | 来源 |
|---|---|---|---|
| `deepseek` | DeepSeek-C++ 1.0 | deepseek.js | 1.5.2 轮 |
| `minimax` | MiniMax-C++ 1.0 | minimax.js | 1.5.2 轮 |
| `qwen` | Qwen-C++ 1.0 | qwen.js | 1.5.2 轮 |
| `deepseekLow` | DeepSeek-C++ 2.7 Low | deepseek-low.js | 2.7.0 轮 |
| `doubao` | Doubao-C++ 2.7 | doubao.js | 2.7.0 轮 |
| `hy4` | HY4-C++ 2.7 | hy4.js | 2.7.0 轮 |
| `mimo` | Mimo-C++ 2.7 | mimo.js | 2.7.0 轮 |
| `step5` | Step5-C++ 2.7 | step5.js | 2.7.0 轮 |
| `glm54` | GLM5.4-C++ 2.7 | glm54.js | 2.7.0 轮 |
| `gpt63` | GPT6.3-C++ 2.7 | gpt63.js | 2.7.0 轮 |

## 2.7.0 轮成绩（9 人循环赛，每对每模式 20 局）

| 名次 | 选手 | 胜率 |
|---|---|---|
| 1 | mimo | 87.1% |
| 2 | minimax | 71.0% |
| 3 | step5 | 59.0% |
| 4 | hy4 | 40.3% |
| 5 | deepseek | 37.4% |
| 6 | ds_official | 36.5% |
| 7 | doubao | 14.9% |

GLM5.4 对基准 83.3%，GPT6.3 新版 vs 旧版 198 局：旧版 55.1% 胜（新版未采用）。
