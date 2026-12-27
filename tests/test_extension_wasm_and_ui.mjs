import assert from "node:assert/strict";
import fs from "node:fs";
import path from "node:path";
import vm from "node:vm";

import { createMiniDomParser, createMockBrowserDoc, makeMiniNode } from "./test_workbench_js_dom.mjs";

const ROOT = path.resolve(import.meta.dirname, "..");
const EXT_DIR = path.join(ROOT, "extension");
const WASM_PATH = path.join(EXT_DIR, "cherry_engine.wasm");
const MiniDOMParser = createMiniDomParser();

const SAMPLE_HTML = `<!DOCTYPE html>
<html lang="zh-CN">
<head>
  <meta charset="utf-8">
  <title>Cherry-MD WASM 测试文章 - 技术文档</title>
  <meta name="author" content="Cherry-MD 团队">
  <meta property="article:published_time" content="2026-12-27">
</head>
<body>
  <header>
    <nav class="navbar"><a href="/">首页</a><a href="/pricing">价格</a><a href="/login">登录</a></nav>
    <div class="promo-banner ad-banner">年末大促：点击领取 999 元广告优惠券！</div>
  </header>
  <main>
    <article class="article-content">
      <h1>Cherry-MD WASM 浏览器离线提炼实战</h1>
      <p>Cherry-MD 将 22.68 KiB 的数学微模型直接编译为 WebAssembly，无需任何本地服务器或云端 API，即可在浏览器内毫秒级甄别网页主体信息并生成标准 Markdown。</p>
      <figure>
        <img src="/img/arch-diagram.png" alt="WASM 本地离线推理架构图" width="720" height="400">
        <figcaption>图 1：纯浏览器本地 WebAssembly 零依赖架构</figcaption>
      </figure>
      <h2>核心指标对比</h2>
      <table>
        <thead><tr><th>特性</th><th>Cherry-MD</th></tr></thead>
        <tbody>
          <tr><td>模型体积</td><td><code>22.68 KiB INT8</code></td></tr>
          <tr><td>运行位置</td><td>浏览器本地 WASM</td></tr>
        </tbody>
      </table>
      <h2>代码示例</h2>
      <pre><code class="language-javascript">const res = await CherryWasmEngine.analyze(html, url);
console.log(res.content_markdown);</code></pre>
    </article>
    <section id="comments" class="comments">
      <h3>用户评论</h3>
      <div class="comment"><p>前排占座！沙发点赞！</p></div>
    </section>
  </main>
  <footer><a href="/privacy">隐私政策</a> · Copyright 2026</footer>
</body>
</html>`;

async function loadWasmRuntimeInContext() {
  const wasmBytes = fs.readFileSync(WASM_PATH);
  const runtimeSrc = fs.readFileSync(path.join(EXT_DIR, "wasm_runtime.js"), "utf8");
  const sandbox = {
    WebAssembly,
    TextEncoder,
    TextDecoder,
    Uint8Array,
    DataView,
    BigInt,
    Date,
    Math,
    JSON,
    Error,
    Number,
    String,
    performance,
    crypto: globalThis.crypto,
    globalThis: null,
  };
  sandbox.globalThis = sandbox;
  vm.runInNewContext(runtimeSrc, sandbox);
  assert.ok(sandbox.CherryWasmEngine, "CherryWasmEngine must attach to globalThis");
  await sandbox.CherryWasmEngine.ensureReady({ wasmBinary: wasmBytes });
  return sandbox.CherryWasmEngine;
}

async function testRealWasmInference() {
  const engine = await loadWasmRuntimeInContext();
  const health = await engine.getHealth();
  assert.equal(health.status, "ok");
  assert.equal(health.mode, "wasm-local");
  assert.equal(health.article.weight_bytes, 23227);

  const res = await engine.analyze(SAMPLE_HTML, "https://cherry-md.dev/guide/wasm", {
    includeSnapshot: true,
  });
  assert.equal(res.document_decision.worth_retaining, true);
  assert.ok(res.engine_latency_ms > 0 && res.engine_latency_ms < 5000);
  assert.ok(res.content_markdown.includes("Cherry-MD 将 22.68 KiB 的数学微模型直接编译为 WebAssembly"));
  assert.ok(res.content_markdown.includes("![WASM 本地离线推理架构图](https://cherry-md.dev/img/arch-diagram.png)"));
  assert.ok(res.content_markdown.includes("```javascript"));
  assert.ok(res.content_markdown.includes("| 特性 | Cherry-MD |"));
  assert.equal(res.content_markdown.includes("广告优惠券"), false, "ad banner must be pruned");
  assert.equal(res.content_markdown.includes("前排占座"), false, "comments must be pruned");
  assert.equal(res.content_markdown.includes("隐私政策"), false, "footer must be pruned");
  assert.ok(res.annotated_html.includes("data-sentinel-block"), "annotated_html must be generated when includeSnapshot=true");
  assert.ok(Array.isArray(res.trace) && res.trace.length > 0);

  const resLight = await engine.analyze(SAMPLE_HTML, "https://cherry-md.dev/guide/wasm", {
    includeSnapshot: false,
  });
  assert.equal(resLight.annotated_html, "");
  assert.equal(resLight.content_markdown, res.content_markdown);

  const realPagesPath = "/tmp/cherry_v6_real_pages.jsonl";
  if (fs.existsSync(realPagesPath)) {
    const lines = fs.readFileSync(realPagesPath, "utf8").split("\n").filter(Boolean);
    for (const line of lines) {
      const rec = JSON.parse(line);
      if (rec.id === "ruanyifeng_grid") {
        const rf = await engine.analyze(rec.html, rec.url, { includeSnapshot: false });
        const imgCount = (rf.content_markdown.match(/!\[[^\]]*\]\(https?:\/\/[^)]+\)/g) || []).length;
        assert.ok(imgCount >= 30, `expected >= 30 inline images on ruanyifeng_grid, got ${imgCount}`);
        assert.equal(rf.content_markdown.includes("发表评论"), false, "ruanyifeng comment form must be pruned");
        console.log(`[PASS] real-page WASM ruanyifeng_grid: ${imgCount} inline images, ${rf.content_markdown.length} chars, ${rf.engine_latency_ms} ms`);
      }
    }
  }
}

async function testBackgroundWorkerZeroServer() {
  const engine = await loadWasmRuntimeInContext();
  const bgSrc = fs.readFileSync(path.join(EXT_DIR, "background.js"), "utf8");
  const sessionStore = new Map();
  const createdTabs = [];
  const executedScripts = [];
  let messageListener = null;
  let pingFailsOnce = true;

  const sandbox = {
    CherryWasmEngine: engine,
    Uint8Array,
    Array,
    Map,
    Date,
    Math,
    String,
    Boolean,
    encodeURIComponent,
    crypto: globalThis.crypto,
    fetch: () => {
      throw new Error("background.js must NOT make external HTTP fetch calls");
    },
    chrome: {
      storage: {
        session: {
          set: async (obj) => {
            for (const [k, v] of Object.entries(obj)) sessionStore.set(k, v);
          },
          get: async (keys) => {
            const out = {};
            for (const k of keys) if (sessionStore.has(k)) out[k] = sessionStore.get(k);
            return out;
          },
          remove: async (k) => { sessionStore.delete(k); },
        },
      },
      tabs: {
        create: async (opts) => { createdTabs.push(opts); },
        query: async () => [],
        sendMessage: async (_tabId, msg) => {
          if (msg && msg.type === "sentinel_ping" && pingFailsOnce) {
            pingFailsOnce = false;
            throw new Error("No receiver");
          }
          return { ok: true };
        },
      },
      scripting: {
        executeScript: async (opts) => { executedScripts.push(opts); },
      },
      runtime: {
        getURL: (p) => "chrome-extension://cherry-md-test-id/" + p,
        onMessage: { addListener(fn) { messageListener = fn; } },
      },
      commands: { onCommand: { addListener() {} } },
    },
    globalThis: null,
  };
  sandbox.globalThis = sandbox;
  vm.runInNewContext(bgSrc, sandbox);
  assert.ok(messageListener, "background.js must register onMessage listener");

  const dispatch = (msg) => new Promise((resolve) => { messageListener(msg, {}, resolve); });

  const h = await dispatch({ type: "sentinel_health" });
  assert.equal(h.ok, true);
  assert.equal(h.data.article.weight_bytes, 23227);

  const a = await dispatch({ type: "sentinel_analyze", html: SAMPLE_HTML, url: "https://cherry-md.dev/p" });
  assert.equal(a.ok, true);
  assert.ok(a.data.content_markdown.includes("Cherry-MD WASM 浏览器离线提炼实战"));

  const st = await dispatch({ type: "sentinel_stash_and_open", html: SAMPLE_HTML, url: "https://cherry-md.dev/p" });
  assert.equal(st.ok, true);
  assert.match(st.stash_id, /^[0-9a-f]{16}$/);
  assert.equal(createdTabs.length, 1);
  assert.equal(createdTabs[0].url, "chrome-extension://cherry-md-test-id/workbench.html?stash=" + st.stash_id);

  const fetched = await dispatch({ type: "sentinel_get_stash", stashId: st.stash_id });
  assert.equal(fetched.ok, true);
  assert.equal(fetched.item.url, "https://cherry-md.dev/p");

  const trig = await dispatch({ type: "sentinel_trigger_tab", tabId: 7, mode: "split" });
  assert.equal(trig.ok, true);
  assert.equal(executedScripts.length, 1);
  assert.deepEqual(Array.from(executedScripts[0].files), ["content_render.js", "content.js"]);
}

async function testContentOverlayAndExtractOnly() {
  const engine = await loadWasmRuntimeInContext();
  const data = await engine.analyze(SAMPLE_HTML, "https://cherry-md.dev/p", { includeSnapshot: false });
  const liveNodes = [
    makeMiniNode("h1", "Cherry-MD WASM 浏览器离线提炼实战"),
    makeMiniNode("p", "Cherry-MD 将 22.68 KiB 的数学微模型直接编译为 WebAssembly，无需任何本地服务器或云端 API。"),
    makeMiniNode("div", "年末大促：点击领取 999 元广告优惠券！"),
  ];
  const { docEl, document: mockDoc } = createMockBrowserDoc(liveNodes);
  docEl.cloneNode = () => ({
    querySelector: () => null,
    querySelectorAll: () => [],
    outerHTML: SAMPLE_HTML,
  });

  let msgListener = null;
  const sandbox = {
    window: { innerWidth: 1440, innerHeight: 900 },
    document: mockDoc,
    DOMParser: MiniDOMParser,
    location: { href: "https://cherry-md.dev/p", hostname: "cherry-md.dev" },
    navigator: { clipboard: { writeText: async () => {} } },
    chrome: {
      storage: { local: { get: async () => ({}), set: async () => {} } },
      runtime: {
        sendMessage: async (msg) => {
          if (msg.type === "sentinel_analyze") return { ok: true, data };
          return { ok: true };
        },
        onMessage: { addListener(fn) { msgListener = fn; } },
      },
    },
  };
  vm.runInNewContext(fs.readFileSync(path.join(EXT_DIR, "content_render.js"), "utf8"), sandbox);
  vm.runInNewContext(fs.readFileSync(path.join(EXT_DIR, "content.js"), "utf8"), sandbox);
  assert.ok(msgListener);

  const extractOnly = await new Promise((resolve) =>
    msgListener({ type: "sentinel_run_mode", mode: "extract-only" }, {}, resolve)
  );
  assert.equal(extractOnly.ok, true);
  assert.ok(extractOnly.markdown.includes("Cherry-MD WASM 浏览器离线提炼实战"));
  assert.equal(mockDoc.getElementById("sentinel-clean-root"), null, "extract-only must not inject overlay");

  const splitRes = await new Promise((resolve) =>
    msgListener({ type: "sentinel_run_mode", mode: "split" }, {}, resolve)
  );
  assert.equal(splitRes.ok, true);
  const host = mockDoc.getElementById("sentinel-clean-root");
  assert.ok(host && host.shadowRoot, "split mode must mount Shadow DOM overlay");
  const styles = sandbox.window.__SENTINEL_RENDER__.SHADOW_STYLES;
  assert.ok(styles.includes("#09090b"), "must use modern Obsidian Glass theme");
  assert.ok(styles.includes("#f43f5e"), "must use Cherry-Rose AI accent");
  assert.ok(styles.includes("dark-reader"), "must support dark reader theme toggle");
}

async function testNoPhantomCloneAndReflowMediaGuard() {
  const engine = await loadWasmRuntimeInContext();
  const data = await engine.analyze(SAMPLE_HTML, "https://aliyun.example.com/product", { includeSnapshot: false });

  function makeDomEl(tag, text = "", attrsInit = {}) {
    const attrs = Object.entries(attrsInit).map(([name, value]) => ({ name, value: String(value) }));
    const children = [];
    const el = {
      nodeType: 1,
      tagName: tag.toUpperCase(),
      id: attrsInit.id || "",
      attributes: attrs,
      childNodes: children,
      children,
      style: {},
      getAttribute(k) {
        const hit = attrs.find((a) => a.name.toLowerCase() === String(k).toLowerCase());
        return hit ? hit.value : null;
      },
      setAttribute(k, v) {
        const key = String(k);
        const hit = attrs.find((a) => a.name.toLowerCase() === key.toLowerCase());
        if (hit) hit.value = String(v);
        else attrs.push({ name: key, value: String(v) });
        if (key.toLowerCase() === "id") el.id = String(v);
      },
      removeAttribute(k) {
        const idx = attrs.findIndex((a) => a.name.toLowerCase() === String(k).toLowerCase());
        if (idx !== -1) attrs.splice(idx, 1);
      },
      appendChild(ch) {
        children.push(ch);
        return ch;
      },
      closest() { return null; },
      attachShadow() {
        const sh = makeMiniNode("#shadow");
        el.shadowRoot = sh;
        return sh;
      },
      get outerHTML() {
        const attrStr = attrs.map((a) => ` ${a.name}="${a.value}"`).join("");
        const inner = children.map((c) => (c.nodeType === 3 ? c.nodeValue : c.outerHTML)).join("");
        return `<${tag.toLowerCase()}${attrStr}>${inner}</${tag.toLowerCase()}>`;
      },
    };
    if (text) children.push({ nodeType: 3, nodeValue: text, textContent: text });
    return el;
  }

  const rootHtml = makeDomEl("html");
  rootHtml.cloneNode = () => {
    throw new Error("captureLiveDomHtml must NEVER call active documentElement.cloneNode(true)!");
  };
  const bodyEl = makeDomEl("body");
  const artEl = makeDomEl("article");
  artEl.appendChild(makeDomEl("h1", "阿里云产品文档"));
  artEl.appendChild(makeDomEl("p", "这是一段用于测试防止视频自动播放的正文内容。"));
  const liveVideo = makeDomEl("video", "", { autoplay: "", src: "https://aliyun.example.com/hero.mp4" });
  liveVideo.paused = true;
  liveVideo.muted = true;
  let pauseCalls = 0;
  liveVideo.pause = () => {
    pauseCalls++;
    liveVideo.paused = true;
  };
  liveVideo.cloneNode = () => {
    throw new Error("HTMLMediaElement must NEVER be cloned!");
  };
  bodyEl.appendChild(artEl);
  bodyEl.appendChild(liveVideo);
  rootHtml.appendChild(bodyEl);

  const headEl = makeMiniNode("head");
  const origHeadAppend = headEl.appendChild.bind(headEl);
  headEl.appendChild = (ch) => {
    const out = origHeadAppend(ch);
    // Simulate host page IntersectionObserver auto-starting the paused video upon layout reflow!
    if (ch && ch.id === "sentinel-split-layout-style") {
      liveVideo.paused = false;
      liveVideo.muted = false;
    }
    return out;
  };

  const mockDocument = {
    documentElement: rootHtml,
    head: headEl,
    body: bodyEl,
    implementation: {
      createHTMLDocument() {
        return {
          createElement: (t) => makeDomEl(t),
          createTextNode: (txt) => ({ nodeType: 3, nodeValue: String(txt), textContent: String(txt) }),
        };
      },
    },
    getElementById(id) {
      return rootHtml.children.find((c) => c.id === id) || headEl.children.find((c) => c.id === id) || null;
    },
    createElement: (t) => makeMiniNode(t),
    createTextNode: (txt) => ({ nodeType: 3, nodeValue: String(txt), textContent: String(txt) }),
    querySelectorAll(sel) {
      if (String(sel).includes("video")) return [liveVideo];
      return [];
    },
  };

  let capturedHtml = "";
  let msgListener = null;
  const sandbox = {
    window: { innerWidth: 1440, innerHeight: 900 },
    document: mockDocument,
    DOMParser: MiniDOMParser,
    location: { href: "https://aliyun.example.com/product", hostname: "aliyun.example.com" },
    navigator: { clipboard: { writeText: async () => {} } },
    setTimeout: (fn) => { fn(); return 0; },
    clearTimeout: () => {},
    chrome: {
      storage: { local: { get: async () => ({}), set: async () => {} } },
      runtime: {
        sendMessage: async (msg) => {
          if (msg.type === "sentinel_analyze") {
            capturedHtml = msg.html;
            return { ok: true, data };
          }
          return { ok: true };
        },
        onMessage: { addListener(fn) { msgListener = fn; } },
      },
    },
  };

  vm.runInNewContext(fs.readFileSync(path.join(EXT_DIR, "content_render.js"), "utf8"), sandbox);
  vm.runInNewContext(fs.readFileSync(path.join(EXT_DIR, "content.js"), "utf8"), sandbox);
  const res = await new Promise((resolve) =>
    msgListener({ type: "sentinel_run_mode", mode: "split" }, {}, resolve)
  );
  assert.equal(res.ok, true);
  assert.equal(capturedHtml.includes("<video"), false, "captured HTML must omit <video> nodes");
  assert.equal(capturedHtml.includes("autoplay"), false, "captured HTML must not contain autoplay");
  assert.ok(capturedHtml.includes("阿里云产品文档"), "article content must still be captured");
  assert.ok(pauseCalls >= 1, "reflow media guard must immediately pause video auto-started by layout reflow");
  assert.equal(liveVideo.paused, true, "previously paused live video must remain paused");
  assert.equal(liveVideo.muted, true, "previously muted live video must remain muted");
}

function testMv3CspAndBrandingHygiene() {
  const manifest = JSON.parse(fs.readFileSync(path.join(EXT_DIR, "manifest.json"), "utf8"));
  assert.equal(manifest.manifest_version, 3);
  assert.ok(
    manifest.content_security_policy.extension_pages.includes("'wasm-unsafe-eval'"),
    "MV3 CSP must permit wasm-unsafe-eval"
  );
  for (const iconPath of Object.values(manifest.icons)) {
    assert.ok(fs.existsSync(path.join(EXT_DIR, iconPath)), `missing icon ${iconPath}`);
  }

  for (const htmlFile of ["popup.html", "workbench.html"]) {
    const src = fs.readFileSync(path.join(EXT_DIR, htmlFile), "utf8");
    const inlineScripts = src.match(/<script(?![^>]*\bsrc=)[^>]*>[\s\S]*?<\/script>/gi) || [];
    assert.equal(inlineScripts.length, 0, `${htmlFile} must not contain inline <script> (MV3 CSP)`);
    assert.equal(/\son[a-z]+\s*=/i.test(src), false, `${htmlFile} must not contain inline event handlers`);
  }

  const forbidden = [
    ["127.0.0.1", "8787"].join(":"),
    ["Sentinel", "VL"].join("-"),
    ["sentinel", "workbench", "upstream"].join("_"),
  ];
  for (const name of fs.readdirSync(EXT_DIR)) {
    if (!/\.(json|html|js)$/.test(name)) continue;
    const text = fs.readFileSync(path.join(EXT_DIR, name), "utf8");
    for (const bad of forbidden) {
      assert.equal(text.includes(bad), false, `extension/${name} must not contain legacy string "${bad}"`);
    }
  }
}

async function main() {
  testMv3CspAndBrandingHygiene();
  await testRealWasmInference();
  await testBackgroundWorkerZeroServer();
  await testContentOverlayAndExtractOnly();
  await testNoPhantomCloneAndReflowMediaGuard();
  console.log("[PASS] test_extension_wasm_and_ui");
}

main().catch((err) => {
  console.error(err);
  process.exit(1);
});
