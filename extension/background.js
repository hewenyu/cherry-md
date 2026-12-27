if (typeof importScripts === "function" && !globalThis.CherryWasmEngine) {
  importScripts("wasm_runtime.js");
}

const MAX_STASH_SLOTS = 8;
const STASH_STORAGE_PREFIX = "cherry_stash_";
const memoryStashes = new Map();

function generateStashId() {
  const buf = new Uint8Array(8);
  if (globalThis.crypto && typeof globalThis.crypto.getRandomValues === "function") {
    globalThis.crypto.getRandomValues(buf);
  } else {
    for (let i = 0; i < buf.length; i++) {
      buf[i] = Math.floor(Math.random() * 256);
    }
  }
  return Array.from(buf, (b) => b.toString(16).padStart(2, "0")).join("");
}

function isValidStashId(id) {
  return typeof id === "string" && /^[0-9a-f]{16}$/.test(id);
}

async function saveStash(html, url) {
  const stashId = generateStashId();
  const item = {
    id: stashId,
    html: String(html || ""),
    url: String(url || ""),
    createdAt: Date.now(),
  };

  memoryStashes.set(stashId, item);
  while (memoryStashes.size > MAX_STASH_SLOTS) {
    const oldestKey = memoryStashes.keys().next().value;
    memoryStashes.delete(oldestKey);
    if (chrome.storage && chrome.storage.session && typeof chrome.storage.session.remove === "function") {
      chrome.storage.session.remove(STASH_STORAGE_PREFIX + oldestKey).catch(() => {});
    }
  }

  if (chrome.storage && chrome.storage.session && typeof chrome.storage.session.set === "function") {
    try {
      await chrome.storage.session.set({ [STASH_STORAGE_PREFIX + stashId]: item });
    } catch (_quotaErr) {
      // Fall back gracefully to in-memory stash if page HTML exceeds session quota.
    }
  }
  return stashId;
}

async function loadStash(stashId) {
  if (!isValidStashId(stashId)) {
    return null;
  }
  if (memoryStashes.has(stashId)) {
    return memoryStashes.get(stashId);
  }
  if (chrome.storage && chrome.storage.session && typeof chrome.storage.session.get === "function") {
    try {
      const key = STASH_STORAGE_PREFIX + stashId;
      const stored = await chrome.storage.session.get([key]);
      if (stored && stored[key]) {
        return stored[key];
      }
    } catch (_err) {}
  }
  return null;
}

async function ensureContentScript(tabId) {
  try {
    await chrome.tabs.sendMessage(tabId, { type: "sentinel_ping" });
  } catch (_err) {
    await chrome.scripting.executeScript({
      target: { tabId },
      files: ["content_render.js", "content.js"],
    });
  }
}

chrome.runtime.onMessage.addListener((message, _sender, sendResponse) => {
  (async () => {
    if (!message || !message.type) {
      sendResponse({ ok: false, error: "Invalid message" });
      return;
    }

    if (message.type === "sentinel_health") {
      const data = await globalThis.CherryWasmEngine.getHealth();
      sendResponse({ ok: true, data });
      return;
    }

    if (message.type === "sentinel_analyze") {
      const data = await globalThis.CherryWasmEngine.analyze(
        message.html || "",
        message.url || "",
        { includeSnapshot: Boolean(message.includeSnapshot) }
      );
      sendResponse({ ok: true, data });
      return;
    }

    if (message.type === "sentinel_stash_and_open") {
      const stashId = await saveStash(message.html || "", message.url || "");
      const openUrl = chrome.runtime.getURL("workbench.html?stash=" + encodeURIComponent(stashId));
      await chrome.tabs.create({ url: openUrl });
      sendResponse({ ok: true, stash_id: stashId, openUrl });
      return;
    }

    if (message.type === "sentinel_get_stash") {
      const item = await loadStash(message.stashId);
      if (!item) {
        sendResponse({ ok: false, error: "快照不存在或已过期" });
        return;
      }
      sendResponse({ ok: true, item });
      return;
    }

    if (message.type === "sentinel_trigger_tab") {
      const tabId = message.tabId;
      await ensureContentScript(tabId);
      const res = await chrome.tabs.sendMessage(tabId, {
        type: "sentinel_run_mode",
        mode: message.mode || "split",
      });
      sendResponse(res || { ok: true });
      return;
    }

    sendResponse({ ok: false, error: "Unknown message type" });
  })().catch((err) => {
    sendResponse({ ok: false, error: String(err && err.message ? err.message : err) });
  });
  return true;
});

chrome.commands.onCommand.addListener(async (command) => {
  if (command !== "toggle-split") return;
  const tabs = await chrome.tabs.query({ active: true, currentWindow: true });
  const active = tabs && tabs[0];
  if (!active || !active.id) return;
  try {
    await ensureContentScript(active.id);
    await chrome.tabs.sendMessage(active.id, {
      type: "sentinel_run_mode",
      mode: "toggle-split",
    });
  } catch (_err) {}
});
