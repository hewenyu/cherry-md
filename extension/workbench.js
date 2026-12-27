(() => {
  const DEMO_URL = "https://docs.example.cloud/zh/ecs/api/run-instances";
  const DEMO_HTML = [
    "<!DOCTYPE html><html lang='zh-CN'><head><meta charset='utf-8'>",
    "<title>RunInstances API 参数参考与调用示例 - 云文档中心</title>",
    "<meta name='author' content='云基础设施架构团队'>",
    "<meta property='article:published_time' content='2026-12-20'>",
    "<style>body{font-family:sans-serif;margin:0;color:#1e293b;background:#f8fafc;line-height:1.65;}",
    ".topbar{background:#09090b;color:#e4e4e7;padding:12px 24px;display:flex;gap:16px;}",
    ".topbar a{color:#a1a1aa;text-decoration:none;font-size:13px;}",
    ".promo{background:linear-gradient(90deg,#f43f5e,#8b5cf6);color:#fff;padding:10px 24px;font-size:13px;font-weight:600;}",
    ".shell{display:grid;grid-template-columns:200px 1fr 200px;gap:18px;padding:18px;}",
    "aside{background:#fff;border:1px solid #e4e4e7;border-radius:8px;padding:12px;font-size:13px;}",
    "article{background:#fff;border:1px solid #e4e4e7;border-radius:10px;padding:22px 26px;}",
    "table.params{width:100%;border-collapse:collapse;margin:14px 0;font-size:13px;}",
    "table.params th,table.params td{border:1px solid #d4d4d8;padding:7px 9px;text-align:left;}",
    "pre{background:#09090b;color:#e4e4e7;padding:12px;border-radius:8px;font-size:12.5px;}",
    "footer{background:#09090b;color:#a1a1aa;padding:14px;text-align:center;font-size:12px;}</style></head><body>",
    "<header><nav class='topbar'><strong>CloudDocs</strong><a href='/products'>全部产品</a><a href='/pricing'>价格</a><a href='/login'>登录</a></nav>",
    "<div class='promo ad-banner'>年末采购季：新客首购云服务器低至 0.8 折，点击领红包立减 500 元！</div></header>",
    "<div class='shell'><aside class='sidebar'><strong>导航目录</strong><ul><li><a href='/zh/ecs/overview'>产品简介</a></li><li><a href='/zh/ecs/api/run-instances'>RunInstances</a></li></ul></aside>",
    "<main><article class='article-content'><h1>RunInstances API 参数参考与调用示例</h1>",
    "<div class='byline'>2026年12月20日 10:30 · 作者：云基础设施架构团队</div>",
    "<p>调用 <code>RunInstances</code> 接口可以在指定可用区内批量创建并启动云服务器实例，同时自动挂载安全组、虚拟交换机与系统盘镜像。</p>",
    "<h2>核心请求参数表</h2><table class='params'><thead><tr><th>参数名称</th><th>类型</th><th>必填</th><th>说明</th></tr></thead><tbody>",
    "<tr><td><code>RegionId</code></td><td>String</td><td>是</td><td>地域 ID，如 <code>cn-hangzhou</code> | <code>us-west-1</code>。</td></tr>",
    "<tr><td><code>ImageId</code></td><td>String</td><td>是</td><td>操作系统镜像 ID，支持公共与自定义镜像。</td></tr>",
    "<tr><td><code>Amount</code></td><td>Integer</td><td>否</td><td>批量创建数量，默认 <code>1</code>，上限 <code>100</code>。</td></tr></tbody></table>",
    "<h2>Python SDK 调用示例</h2>",
    "<pre class='line-numbers'><code class='language-python'><span class='line-numbers-rows'><span>1</span><span>2</span><span>3</span></span>def launch_cluster(region: str, count: int = 2):\n    client = EcsClient(region_id=region)\n    return client.run_instances(amount=count)</code></pre>",
    "<blockquote>注意：单次创建超过 20 台实例时建议开启 <code>MinAmount</code> 参数避免整批回滚。</blockquote>",
    "<div><a href='/zh/ecs/api/prev'>上一页</a> <a href='/zh/ecs/api/index'>返回目录</a> <a href='/zh/ecs/api/next' rel='next'>下一页</a></div>",
    "</article><section class='related'><p>相关阅读：更多热门推荐文章与限时活动精选</p></section></main>",
    "<aside class='promo-sidebar'><strong>下载 App 极速版</strong><p>手机端随时管理实例，领红包。</p><a href='/dl/app.apk' class='ad-btn'>立即下载 App</a></aside></div>",
    "<footer class='site-footer'><a href='/privacy'>隐私政策</a> · <a href='/terms'>服务条款</a></footer></body></html>",
  ].join("");

  const R = window.__SENTINEL_RENDER__ || {};
  const origFrame = document.getElementById("orig-frame");
  const traceListPane = document.getElementById("trace-list-pane");
  const statusBanner = document.getElementById("status-banner");
  const pasteDrawer = document.getElementById("paste-drawer");
  const pasteUrl = document.getElementById("paste-url");
  const pasteHtml = document.getElementById("paste-html");
  const viewReader = document.getElementById("view-reader");
  const viewMarkdown = document.getElementById("view-markdown");
  const viewJson = document.getElementById("view-json");
  const mdOut = document.getElementById("md-out");
  const jsonOut = document.getElementById("json-out");
  const btnXrayOn = document.getElementById("btn-xray-on");
  const btnXrayOff = document.getElementById("btn-xray-off");
  const btnTraceList = document.getElementById("btn-trace-list");
  const tabReader = document.getElementById("tab-reader");
  const tabMarkdown = document.getElementById("tab-markdown");
  const tabJson = document.getElementById("tab-json");
  const btnTheme = document.getElementById("btn-theme");
  const btnCopyMd = document.getElementById("btn-copy-md");

  let lastResult = null;
  let xrayEnabled = true;
  let readerTheme = "light";

  function showStatus(msg, isErr) {
    if (!msg) {
      statusBanner.className = "status-banner";
      return;
    }
    statusBanner.textContent = msg;
    statusBanner.className = "status-banner show" + (isErr ? " err" : "");
  }

  function bindOrigFrameNavigation() {
    try {
      const doc = origFrame.contentDocument;
      if (!doc || doc.__cherryNavBound) return;
      doc.__cherryNavBound = true;
      doc.addEventListener("click", (ev) => {
        const target = ev && ev.target;
        const anchor = target && typeof target.closest === "function" ? target.closest("a[href]") : null;
        if (!anchor) return;
        const rawHref = String(anchor.getAttribute("href") || "").trim();
        if (!rawHref || rawHref.startsWith("#")) return;
        const resolved = String(anchor.href || "").trim();
        if (resolved.startsWith("http://") || resolved.startsWith("https://")) {
          if (typeof ev.preventDefault === "function") ev.preventDefault();
          window.open(resolved, "_blank", "noopener,noreferrer");
        }
      });
    } catch (_e) {}
  }

  function applyXrayState() {
    try {
      const doc = origFrame.contentDocument;
      if (!doc || !doc.documentElement) return;
      if (xrayEnabled) doc.documentElement.setAttribute("data-sentinel-xray", "1");
      else doc.documentElement.removeAttribute("data-sentinel-xray");
      bindOrigFrameNavigation();
    } catch (_e) {}
  }

  function focusBlockInFrame(blockIndex) {
    traceListPane.style.display = "none";
    origFrame.style.display = "block";
    try {
      const doc = origFrame.contentDocument;
      if (!doc) return;
      doc.querySelectorAll('[data-sentinel-focus="1"]').forEach((el) => el.removeAttribute("data-sentinel-focus"));
      const target = doc.querySelector('[data-sentinel-block="' + String(blockIndex) + '"]');
      if (target) {
        target.setAttribute("data-sentinel-focus", "1");
        target.scrollIntoView({ behavior: "smooth", block: "center" });
      }
    } catch (_e) {}
  }

  function renderReaderView(data) {
    viewReader.textContent = "";
    const card = document.createElement("article");
    card.className = "card" + (readerTheme === "dark" ? " dark-reader" : "");
    if (typeof R.renderReaderBody === "function") {
      R.renderReaderBody(card, data, focusBlockInFrame);
    }
    const nav = data.navigation || {};
    const pagerEntries = [
      ["← 上一页 / 上一章", nav.prev_url],
      ["目录", nav.toc_url],
      ["下一页 / 下一章 →", nav.next_url],
    ].filter(([, href]) => typeof R.isSafeHttpUrl === "function" ? R.isSafeHttpUrl(href) : /^https?:\/\//i.test(String(href || "")));
    if (pagerEntries.length) {
      const bar = document.createElement("div");
      bar.className = "pager";
      for (const [lbl, href] of pagerEntries) {
        const a = document.createElement("a");
        a.href = href;
        a.target = "_blank";
        a.rel = "noopener noreferrer";
        a.textContent = lbl;
        bar.appendChild(a);
      }
      card.appendChild(bar);
    }
    viewReader.appendChild(card);
  }

  function renderResult(data) {
    lastResult = data;
    showStatus("", false);

    const u = data.final_url || "(本地粘贴 HTML)";
    const kpiUrlEl = document.getElementById("kpi-url");
    kpiUrlEl.textContent = "";
    const shortU = u.length > 48 ? u.slice(0, 48) + "..." : u;
    if (u.startsWith("http://") || u.startsWith("https://")) {
      const link = document.createElement("a");
      link.href = u;
      link.target = "_blank";
      link.rel = "noopener noreferrer";
      link.style.color = "inherit";
      link.style.textDecoration = "underline";
      link.textContent = shortU;
      kpiUrlEl.appendChild(link);
    } else {
      kpiUrlEl.textContent = shortU;
    }

    const dd = data.document_decision;
    if (dd && dd.fine_page_type) {
      document.getElementById("kpi-route").textContent =
        (dd.worth_retaining ? "值得留存" : "非正文页") +
        " (" + (Number(dd.keep_prob || 0) * 100).toFixed(1) + "%)";
    } else {
      const rt = data.route || {};
      document.getElementById("kpi-route").textContent =
        (rt.target || "html_article") + " (" + (Number(rt.confidence || 0) * 100).toFixed(1) + "%)";
    }

    const artW = data.article || {};
    document.getElementById("kpi-weights").textContent =
      Number(artW.weight_bytes || 0) > 0
        ? (Number(artW.weight_bytes) / 1024).toFixed(2) + " KiB INT8"
        : "22.68 KiB INT8";
    document.getElementById("kpi-engine-ms").textContent =
      Number(data.engine_latency_ms || 0).toFixed(2) + " ms";
    const ts = data.token_stats || {};
    document.getElementById("kpi-tokens").textContent =
      (ts.raw_estimated_tokens || 0) + " → " + (ts.clean_estimated_tokens || 0) +
      " (-" + (Number(ts.token_savings_ratio || 0) * 100).toFixed(1) + "%)";

    origFrame.onload = applyXrayState;
    origFrame.srcdoc = data.annotated_html || "<html><body><p>无快照</p></body></html>";

    const trace = Array.isArray(data.trace) ? data.trace : [];
    let kept = 0;
    let pruned = 0;
    traceListPane.textContent = "";
    for (const tr of trace) {
      if (tr.kept) kept++; else pruned++;
    }
    if (typeof R.renderTraceTab === "function") {
      R.renderTraceTab(traceListPane, trace, (idx) => {
        setLeftMode("xray-on");
        focusBlockInFrame(idx);
      });
    }
    btnTraceList.textContent = "AI 决策流 (" + pruned + " 剔 / " + kept + " 留)";

    renderReaderView(data);
    mdOut.textContent = data.content_markdown || "";
    const summary = Object.assign({}, data, {
      annotated_html: "[" + String((data.annotated_html || "").length) + " chars]",
    });
    jsonOut.textContent = JSON.stringify(summary, null, 2);
  }

  function setLeftMode(mode) {
    btnXrayOn.classList.remove("active");
    btnXrayOff.classList.remove("active");
    btnTraceList.classList.remove("active");
    if (mode === "trace") {
      btnTraceList.classList.add("active");
      origFrame.style.display = "none";
      traceListPane.style.display = "block";
    } else {
      origFrame.style.display = "block";
      traceListPane.style.display = "none";
      xrayEnabled = (mode === "xray-on");
      (xrayEnabled ? btnXrayOn : btnXrayOff).classList.add("active");
      applyXrayState();
    }
  }

  function setRightTab(tab) {
    tabReader.classList.remove("active");
    tabMarkdown.classList.remove("active");
    tabJson.classList.remove("active");
    viewReader.classList.add("hidden");
    viewMarkdown.classList.add("hidden");
    viewJson.classList.add("hidden");
    if (tab === "markdown") {
      tabMarkdown.classList.add("active");
      viewMarkdown.classList.remove("hidden");
    } else if (tab === "json") {
      tabJson.classList.add("active");
      viewJson.classList.remove("hidden");
    } else {
      tabReader.classList.add("active");
      viewReader.classList.remove("hidden");
    }
  }

  async function analyzeHtml(html, url) {
    showStatus("正在通过本地 WebAssembly 微模型毫秒级提炼...", false);
    try {
      const data = await globalThis.CherryWasmEngine.analyze(html, url || "", { includeSnapshot: true });
      renderResult(data);
    } catch (err) {
      showStatus("本地提炼失败: " + String(err && err.message ? err.message : err), true);
    }
  }

  async function loadStash(stashId) {
    showStatus("正在从本地会话加载网页快照并提炼...", false);
    try {
      const resp = await chrome.runtime.sendMessage({ type: "sentinel_get_stash", stashId });
      if (!resp || !resp.ok || !resp.item) {
        showStatus("快照不存在或已过期，已自动加载内置示例。", true);
        await analyzeHtml(DEMO_HTML, DEMO_URL);
        return;
      }
      await analyzeHtml(resp.item.html || "", resp.item.url || "");
    } catch (err) {
      showStatus("加载快照失败: " + String(err), true);
    }
  }

  document.getElementById("btn-demo").addEventListener("click", () => analyzeHtml(DEMO_HTML, DEMO_URL));
  document.getElementById("btn-toggle-paste").addEventListener("click", () => pasteDrawer.classList.toggle("open"));
  document.getElementById("btn-analyze-html").addEventListener("click", () => {
    if (!pasteHtml.value.trim()) {
      showStatus("请先粘贴 HTML 源码", true);
      return;
    }
    analyzeHtml(pasteHtml.value, pasteUrl.value.trim());
  });

  btnTheme.addEventListener("click", () => {
    readerTheme = readerTheme === "dark" ? "light" : "dark";
    btnTheme.textContent = readerTheme === "dark" ? "☀ 浅色" : "☾ 夜读";
    if (lastResult) renderReaderView(lastResult);
  });

  btnXrayOn.addEventListener("click", () => setLeftMode("xray-on"));
  btnXrayOff.addEventListener("click", () => setLeftMode("xray-off"));
  btnTraceList.addEventListener("click", () => setLeftMode("trace"));
  tabReader.addEventListener("click", () => setRightTab("reader"));
  tabMarkdown.addEventListener("click", () => setRightTab("markdown"));
  tabJson.addEventListener("click", () => setRightTab("json"));

  btnCopyMd.addEventListener("click", () => {
    if (!lastResult) return;
    navigator.clipboard.writeText(lastResult.content_markdown || "").then(() => {
      const origText = btnCopyMd.textContent;
      btnCopyMd.textContent = "✓ 已复制 Markdown";
      setTimeout(() => { btnCopyMd.textContent = origText; }, 1500);
    });
  });

  const stashId = new URLSearchParams(location.search).get("stash");
  if (stashId && globalThis.chrome && chrome.runtime && typeof chrome.runtime.sendMessage === "function") {
    loadStash(stashId);
  } else {
    analyzeHtml(DEMO_HTML, DEMO_URL);
  }
})();
