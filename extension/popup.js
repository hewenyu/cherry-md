const healthBox = document.getElementById("health-box");
const healthText = document.getElementById("health-text");
const chkAuto = document.getElementById("chk-auto");
const autoLabel = document.getElementById("auto-label");
const copyMdLabel = document.getElementById("copy-md-label");

let activeTab = null;
let activeHost = "";

function setStatus(text, kind) {
  healthText.textContent = text;
  healthBox.className = "status" + (kind ? " " + kind : "");
}

async function checkHealth() {
  setStatus("正在预热内置 WASM 微模型...", "");
  const res = await chrome.runtime.sendMessage({ type: "sentinel_health" });
  if (!res || !res.ok || !res.data) {
    setStatus("引擎加载失败: " + ((res && res.error) || "请重新加载扩展"), "err");
    return;
  }
  const art = res.data.article || {};
  const sizeKb = Number(art.weight_bytes || 0) > 0
    ? (Number(art.weight_bytes) / 1024).toFixed(2) + " KiB INT8"
    : "WASM";
  setStatus("内置引擎就绪 · " + sizeKb + " · 100% 本地离线", "ok");
}

async function triggerMode(mode) {
  if (!activeTab || !activeTab.id) {
    setStatus("当前标签页不支持网页提炼", "err");
    return;
  }
  setStatus("正在通过本地 WASM 微模型提炼 DOM ...", "");
  const res = await chrome.runtime.sendMessage({
    type: "sentinel_trigger_tab",
    tabId: activeTab.id,
    mode,
  });
  if (!res || !res.ok) {
    setStatus("执行失败: " + ((res && res.error) || "请确认当前是普通网页"), "err");
    return;
  }
  window.close();
}

async function copyCurrentPageMarkdown() {
  if (!activeTab || !activeTab.id) {
    setStatus("当前标签页不支持网页提炼", "err");
    return;
  }
  setStatus("正在本地毫秒级提炼 Markdown ...", "");
  const res = await chrome.runtime.sendMessage({
    type: "sentinel_trigger_tab",
    tabId: activeTab.id,
    mode: "extract-only",
  });
  if (!res || !res.ok) {
    setStatus("提炼失败: " + ((res && res.error) || "请确认当前是普通网页"), "err");
    return;
  }
  const md = String(res.markdown || "");
  await navigator.clipboard.writeText(md);
  const ratio = Number((res.token_stats && res.token_stats.token_savings_ratio) || 0) * 100;
  const ms = Number(res.engine_latency_ms || 0).toFixed(1);
  if (copyMdLabel) {
    copyMdLabel.textContent = "✓ 已复制 MD";
    setTimeout(() => {
      copyMdLabel.textContent = "一键复制 MD";
    }, 1800);
  }
  setStatus("✓ 已复制纯净 Markdown · " + ms + " ms · 瘦身 " + ratio.toFixed(1) + "%", "ok");
}

async function init() {
  const stored = await chrome.storage.local.get(["autoDomains"]);
  const tabs = await chrome.tabs.query({ active: true, currentWindow: true });
  activeTab = tabs && tabs[0] ? tabs[0] : null;
  if (activeTab && activeTab.url) {
    try {
      const parsed = new URL(activeTab.url);
      if (parsed.protocol === "http:" || parsed.protocol === "https:") {
        activeHost = parsed.hostname;
        autoLabel.textContent = activeHost + " · 翻页自动净化";
        const autoDomains = stored.autoDomains || {};
        chkAuto.checked = Boolean(autoDomains[activeHost]);
      } else {
        autoLabel.textContent = "仅支持 http / https 网页";
        chkAuto.disabled = true;
      }
    } catch (_err) {}
  }

  await checkHealth();
}

document.getElementById("btn-split").addEventListener("click", () => triggerMode("split"));
document.getElementById("btn-reader").addEventListener("click", () => triggerMode("reader"));
document.getElementById("btn-copy-md").addEventListener("click", () => {
  copyCurrentPageMarkdown().catch((err) => setStatus("复制失败: " + String(err), "err"));
});
document.getElementById("btn-workbench").addEventListener("click", () => triggerMode("stash"));

chkAuto.addEventListener("change", async () => {
  if (!activeHost) return;
  const stored = await chrome.storage.local.get(["autoDomains"]);
  const autoDomains = stored.autoDomains || {};
  if (chkAuto.checked) {
    autoDomains[activeHost] = "split";
  } else {
    delete autoDomains[activeHost];
  }
  await chrome.storage.local.set({ autoDomains });
});

init().catch((err) => setStatus("初始化失败: " + String(err), "err"));
