# Cherry-MD

> **装一个浏览器插件就行** —— 内置 **22.68 KiB** 数学微模型（WebAssembly），**零后端、零 API、零外网请求**，100% 在浏览器本地离线甄别网页正文并提炼纯净 Markdown。
>
> *A single standalone Chrome/Edge MV3 extension powered by an embedded **22.68 KiB** INT8 mathematical micro-model compiled to WebAssembly. Zero servers, zero API keys, 100% offline in your browser.*

---

## 核心特性

- **装完即用，零后端零配置**：无需启动本地服务、无需申请 API Key、无需安装 Python/Node，加载 `extension/` 文件夹即可在任意网页使用。
- **22.68 KiB 零词表数学微模型 + WASM 本地推理**：C++20 引擎与 INT8 量化权重直接编译进 `extension/cherry_engine.wasm`，利用 DOM 结构树特征 + 次模去重 + 树 CRF 精确推理，毫秒级区分正文与广告/侧边栏/推荐流/评论区，网页数据永不出浏览器。
- **原地双栏 AI 透视 (`Alt+Shift+S`)**：不改变当前网页 URL，左栏原网页实时叠加红剔绿留语义透视且可继续交互翻页，右栏同步呈现纯净阅读、标准 Markdown、AI 节点决策流与 JSON 明细。
- **一键复制纯净 Markdown**：点击浏览器插件图标中的 **「一键复制 MD」**，直接把当前网页提炼为保留配图、代码块、表格与 LaTeX 公式的干净 Markdown 写入剪贴板，方便粘贴进 Obsidian / Notion / AI 对话框。
- **现代 AI 视觉与夜读支持**：采用 Obsidian Glass + Cherry-Violet 现代深色毛玻璃界面，支持 **浅色纸张 / 深色夜读** 一键切换，并内置独立全屏 **AI 对照工作台**（支持直接粘贴任意 HTML 离线测试）。

---

## 3 步快速安装（Chrome / Edge / Arc / Brave）

1. **获取代码**
   - 点击本仓库右上角 **Code → Download ZIP** 并解压；或执行：
     ```bash
     git clone https://github.com/hewenyu/cherry-md.git
     ```
2. **打开浏览器扩展管理页**
   - Chrome / Arc / Brave 地址栏输入：`chrome://extensions`
   - Edge 地址栏输入：`edge://extensions`
   - 开启右上角的 **「开发者模式」**。
3. **加载扩展**
   - 点击左上角 **「加载已解压的扩展程序」**，选择仓库内的 **`extension`** 文件夹即可完成安装！

---

## 使用方式

| 入口 / 快捷键 | 功能说明 |
| :--- | :--- |
| **`Alt + Shift + S`**（任意网页） | 一键开启 / 关闭 **原地双栏 AI 透视**（左栏原站红剔绿留，右栏纯净阅读与 Markdown） |
| 点击工具栏 **Cherry-MD 图标 → 原地双栏 AI 透视** | 进入双栏对照模式；拖动中轴可自由调节比例，点击右侧段落可自动定位原网页对应区块 |
| 点击图标 → **沉浸纯净阅读** | 全屏无噪阅读当前网页（支持浅色/夜读切换与上/下一章翻页） |
| 点击图标 → **一键复制 MD** | 毫秒级提炼当前网页正文并直接复制纯净 Markdown 到剪贴板 |
| 点击图标 → **打开独立 AI 对照工作台** | 在新标签页打开沙盒工作台，查看完整红剔绿留快照，或直接粘贴任意 HTML 源码离线提炼 |
| 弹窗底部 **当前站点翻页自动提炼** | 开启后，在该站点点击「下一页 / 下一章」时自动保持净化视图 |

---

## 目录结构

```text
cherry-md/
├── extension/                 # 直接在 chrome://extensions 加载此目录即可使用
│   ├── manifest.json          # Chrome MV3 扩展清单（启用 wasm-unsafe-eval）
│   ├── cherry_engine.wasm     # 预编译 C++20 引擎 + 内置 22.68 KiB INT8 模型
│   ├── wasm_runtime.js        # 轻量零依赖 WebAssembly 运行时封装
│   ├── background.js          # MV3 本地推理 Service Worker（零外网请求）
│   ├── popup.html / popup.js  # 扩展弹窗控制面板
│   ├── content_render.js      # Shadow DOM 安全渲染器与现代 AI 样式系统
│   ├── content.js             # 原地双栏透视 / 全屏阅读 / 翻页同步
│   ├── workbench.html / .js   # 扩展内置独立双栏 AI 对照工作台
│   └── icons/                 # 扩展图标
├── models/
│   ├── math_cherry_v6.sxm     # 23,227 字节（22.68 KiB）INT8 原始模型权重
│   └── model_spec.json        # 模型结构与 SHA-256 校验元数据
├── include/ & src/            # 纯推理 C++20 源码（HTML DOM / 数学推理 / AST Markdown / WASM ABI）
├── scripts/build_wasm.sh      # 使用 wasi-sdk 从 C++20 源码复现编译 cherry_engine.wasm
└── tests/                     # C++20 单元测试与 Node.js 真实 WASM + UI 端到端测试
```

---

## 开发者构建与验证（普通用户无需执行）

如果修改了 C++20 引擎源码，可随时重新编译 WebAssembly 并运行全套测试：

```bash
# 1. 重新编译 extension/cherry_engine.wasm（自动拉取官方 wasi-sdk-24.0 到 /tmp）
bash scripts/build_wasm.sh

# 2. 运行原生 C++20 单测 + 真实 WASM & 扩展 UI 测试
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release -DCHERRY_MD_WERROR=ON
cmake --build build -j
ctest --test-dir build --output-on-failure
```

## License

[Apache-2.0](LICENSE)
