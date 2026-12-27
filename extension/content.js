(() => {
  if (window.__SENTINEL_CONTENT_READY__) {
    return;
  }
  window.__SENTINEL_CONTENT_READY__ = true;

  const ROOT_ID = "sentinel-clean-root";
  const XRAY_STYLE_ID = "sentinel-live-xray-style";
  const SPLIT_LAYOUT_STYLE_ID = "sentinel-split-layout-style";
  const SESSION_MODE_KEY = "__cherry_active_mode__";
  const READER_THEME_KEY = "__cherry_reader_theme__";
  const DEFAULT_SPLIT_PCT = 50;
  const R = window.__SENTINEL_RENDER__ || {};

  let currentMode = null;
  let splitWidthPct = DEFAULT_SPLIT_PCT;
  let activeTab = "reader";
  let readerTheme = "light";
  let lastResult = null;
  let xrayActive = true;
  let traceElementMap = new Map();
  let lastObservedHref = location.href;
  let urlWatchTimer = null;
  let refreshTimer = null;
  let purifySeq = 0;

  try {
    const savedTheme = localStorage.getItem(READER_THEME_KEY);
    if (savedTheme === "dark" || savedTheme === "light") readerTheme = savedTheme;
  } catch (_e) {}

  function readSessionMode() {
    try {
      const m = sessionStorage.getItem(SESSION_MODE_KEY);
      return m === "split" || m === "reader" ? m : null;
    } catch (_e) { return null; }
  }

  function writeSessionMode(mode) {
    try {
      if (mode === "split" || mode === "reader") sessionStorage.setItem(SESSION_MODE_KEY, mode);
      else sessionStorage.removeItem(SESSION_MODE_KEY);
    } catch (_e) {}
  }

  function toggleReaderTheme() {
    readerTheme = readerTheme === "dark" ? "light" : "dark";
    try { localStorage.setItem(READER_THEME_KEY, readerTheme); } catch (_e) {}
    if (lastResult && currentMode) {
      renderShadowOverlay(lastResult, currentMode);
    }
  }

  const INERT_SKIP_TAGS = new Set(["script", "video", "audio", "object", "embed"]);
  const INERT_OWN_IDS = new Set([ROOT_ID, XRAY_STYLE_ID, SPLIT_LAYOUT_STYLE_ID]);

  function cloneNodeIntoInertDoc(srcNode, inertDoc, depth) {
    if (!srcNode || depth > 256) return null;
    const nt = srcNode.nodeType;
    if (nt === 3) {
      return inertDoc.createTextNode(srcNode.nodeValue !== undefined ? srcNode.nodeValue : (srcNode.textContent || ""));
    }
    if (nt !== 1) return null;
    const rawId = srcNode.id || (typeof srcNode.getAttribute === "function" ? srcNode.getAttribute("id") : "");
    if (rawId && INERT_OWN_IDS.has(String(rawId))) return null;
    const tag = String(srcNode.tagName || "").toLowerCase();
    if (!tag || INERT_SKIP_TAGS.has(tag)) return null;

    let dst;
    try {
      dst = inertDoc.createElement(tag);
    } catch (_e) {
      return null;
    }
    const attrs = srcNode.attributes;
    if (attrs) {
      for (let i = 0; i < attrs.length; i++) {
        const a = attrs[i];
        if (!a || !a.name) continue;
        const aname = String(a.name).toLowerCase();
        if (aname === "autoplay") continue;
        try {
          dst.setAttribute(a.name, a.value);
        } catch (_e) {}
      }
    }
    if (tag === "img") {
      const liveSrc = srcNode.currentSrc || "";
      if (liveSrc.startsWith("http://") || liveSrc.startsWith("https://")) {
        const attrSrc = (typeof srcNode.getAttribute === "function" ? srcNode.getAttribute("src") : "") || "";
        if (!attrSrc || attrSrc.startsWith("data:")) {
          try {
            dst.setAttribute("data-original", liveSrc);
          } catch (_e) {}
        }
      }
    }
    const children = srcNode.childNodes;
    if (children) {
      for (let i = 0; i < children.length; i++) {
        const clonedChild = cloneNodeIntoInertDoc(children[i], inertDoc, depth + 1);
        if (clonedChild) dst.appendChild(clonedChild);
      }
    }
    return dst;
  }

  function captureLiveDomHtml() {
    const rootEl = document.documentElement;
    if (!rootEl) return "";
    if (document.implementation && typeof document.implementation.createHTMLDocument === "function") {
      const inertDoc = document.implementation.createHTMLDocument("");
      const clonedRoot = cloneNodeIntoInertDoc(rootEl, inertDoc, 0);
      if (clonedRoot && typeof clonedRoot.outerHTML === "string") {
        return "<!DOCTYPE html>\n" + clonedRoot.outerHTML;
      }
    }
    if (typeof rootEl.cloneNode === "function") {
      const clone = rootEl.cloneNode(true);
      for (const id of [ROOT_ID, XRAY_STYLE_ID, SPLIT_LAYOUT_STYLE_ID]) {
        const own = clone.querySelector("#" + id);
        if (own) own.remove();
      }
      if (typeof clone.querySelectorAll === "function") {
        for (const m of clone.querySelectorAll("video,audio")) {
          if (typeof m.remove === "function") m.remove();
        }
      }
      const liveImgs = document.querySelectorAll("img");
      const cloneImgs = clone.querySelectorAll("img");
      for (let i = 0, n = Math.min(liveImgs.length, cloneImgs.length); i < n; i++) {
        const liveSrc = liveImgs[i].currentSrc || "";
        if (liveSrc.startsWith("http://") || liveSrc.startsWith("https://")) {
          const attrSrc = cloneImgs[i].getAttribute("src") || "";
          if (!attrSrc || attrSrc.startsWith("data:")) cloneImgs[i].setAttribute("data-original", liveSrc);
        }
      }
      return "<!DOCTYPE html>\n" + clone.outerHTML;
    }
    return "<!DOCTYPE html>\n" + (rootEl.outerHTML || "");
  }

  function snapshotLiveMediaState() {
    if (typeof document.querySelectorAll !== "function") {
      return { all: [], pausedBefore: [], mutedBefore: new Map() };
    }
    const all = Array.from(document.querySelectorAll("video,audio")).filter(
      (el) => !(typeof el.closest === "function" && el.closest("#" + ROOT_ID))
    );
    const pausedBefore = [];
    const mutedBefore = new Map();
    for (const el of all) {
      if (el && el.paused) pausedBefore.push(el);
      if (el) mutedBefore.set(el, Boolean(el.muted));
    }
    return { all, pausedBefore, mutedBefore };
  }

  function guardLiveMediaPlayback(mediaSnap, pauseAll) {
    if (!mediaSnap) return;
    const enforce = () => {
      const targets = pauseAll ? mediaSnap.all : mediaSnap.pausedBefore;
      for (const el of targets) {
        if (!el) continue;
        if (!el.paused && typeof el.pause === "function") {
          try { el.pause(); } catch (_e) {}
        }
        if (mediaSnap.mutedBefore.has(el) && mediaSnap.mutedBefore.get(el) && !el.muted) {
          try { el.muted = true; } catch (_e) {}
        }
      }
    };
    enforce();
    if (typeof requestAnimationFrame === "function") {
      requestAnimationFrame(enforce);
    }
    if (typeof setTimeout === "function") {
      setTimeout(enforce, 80);
      setTimeout(enforce, 300);
    }
  }

  function clearSplitLayout() {
    const st = document.getElementById(SPLIT_LAYOUT_STYLE_ID);
    if (st) st.remove();
    if (document.documentElement && document.documentElement.style &&
        typeof document.documentElement.style.removeProperty === "function") {
      document.documentElement.style.removeProperty("--sentinel-split-w");
    }
  }

  function computeLeftPanePx(pct) {
    const vw = typeof window.innerWidth === "number" && window.innerWidth > 0 ? window.innerWidth : 1280;
    const leftPct = Math.max(25, Math.min(75, 100 - pct));
    return Math.max(240, Math.floor(vw * (leftPct / 100)));
  }

  function setSplitWidthPct(pct) {
    splitWidthPct = Math.min(75, Math.max(25, Math.round(pct)));
    const wCss = splitWidthPct + "vw";
    if (document.documentElement && document.documentElement.style &&
        typeof document.documentElement.style.setProperty === "function") {
      document.documentElement.style.setProperty("--sentinel-split-w", wCss);
    }
    const host = document.getElementById(ROOT_ID);
    if (host && currentMode === "split") {
      host.style.width = wCss;
    }
    const mediaSnap = snapshotLiveMediaState();
    const st = document.getElementById(SPLIT_LAYOUT_STYLE_ID);
    if (!st) return;

    const leftPx = computeLeftPanePx(splitWidthPct);
    st.textContent =
      "body { box-sizing: border-box !important; width: " + leftPx + "px !important; " +
      "max-width: " + leftPx + "px !important; min-width: 0 !important; " +
      "margin-left: 0 !important; margin-right: 0 !important; overflow-x: auto !important; }";
    guardLiveMediaPlayback(mediaSnap, false);
  }

  function applySplitLayout() {
    clearSplitLayout();
    const style = document.createElement("style");
    style.id = SPLIT_LAYOUT_STYLE_ID;
    document.head.appendChild(style);
    setSplitWidthPct(splitWidthPct);
  }

  function clearLiveXray() {
    const st = document.getElementById(XRAY_STYLE_ID);
    if (st) st.remove();
    document.querySelectorAll("[data-sentinel-live-status],[data-sentinel-live-focus]").forEach((el) => {
      el.removeAttribute("data-sentinel-live-status");
      el.removeAttribute("data-sentinel-live-badge");
      el.removeAttribute("data-sentinel-live-focus");
    });
  }

  function matchesImgElement(img, needleLower) {
    if (!img || !needleLower) return false;
    const alt = String((typeof img.getAttribute === "function" ? img.getAttribute("alt") : "") || img.alt || "")
      .replace(/\s+/g, " ")
      .trim()
      .toLowerCase();
    if (needleLower.length === 1) {
      return alt === needleLower;
    }
    const prefix = needleLower.slice(0, Math.min(24, needleLower.length));
    if (
      alt &&
      (alt === needleLower ||
        alt.startsWith(prefix) ||
        alt.includes(prefix) ||
        (alt.length >= 2 && needleLower.includes(alt)))
    ) {
      return true;
    }
    const srcs = [
      typeof img.getAttribute === "function" ? img.getAttribute("src") : "",
      img.currentSrc || "",
      img.src || "",
      typeof img.getAttribute === "function" ? img.getAttribute("data-original") : "",
    ]
      .map((s) => String(s || "").trim().toLowerCase())
      .filter((s) => s.length >= 4);
    for (const s of srcs) {
      if (s === needleLower || s.includes(needleLower) || needleLower.includes(s)) {
        return true;
      }
    }
    return false;
  }

  function applyLiveXray(trace) {
    clearLiveXray();
    traceElementMap = new Map();
    if (!Array.isArray(trace) || trace.length === 0) {
      return;
    }
    const style = document.createElement("style");
    style.id = XRAY_STYLE_ID;
    style.textContent =
      (xrayActive
        ? '[data-sentinel-live-status="kept"]{outline:1.5px solid rgba(16,185,129,0.78)!important;outline-offset:2px!important;background:linear-gradient(90deg,rgba(16,185,129,0.09),rgba(16,185,129,0.02))!important;border-radius:4px!important;transition:all 0.18s ease!important;}' +
          '[data-sentinel-live-status="pruned"]{outline:1.5px dashed rgba(244,63,94,0.62)!important;outline-offset:1px!important;background:rgba(244,63,94,0.06)!important;opacity:0.36!important;filter:saturate(0.65)!important;border-radius:4px!important;transition:all 0.18s ease!important;}'
        : "") +
      '[data-sentinel-live-focus="1"]{outline:2.5px solid #f43f5e!important;box-shadow:0 0 0 6px rgba(244,63,94,0.24)!important;opacity:1!important;filter:none!important;scroll-margin-top:48px!important;}';
    document.head.appendChild(style);

    const candidates = Array.from(
      document.querySelectorAll("h1,h2,h3,h4,h5,h6,p,li,blockquote,pre,table,figure,img,div")
    ).filter((el) => !el.closest("#" + ROOT_ID));

    const norm = (s) => String(s || "").replace(/\s+/g, " ").trim().slice(0, 48);
    const used = new Set();
    const markMatch = (el, tr) => {
      if (xrayActive) {
        el.setAttribute("data-sentinel-live-status", tr.kept ? "kept" : "pruned");
      }
      traceElementMap.set(tr.block_index, el);
      used.add(el);
      if (el.tagName.toLowerCase() === "figure" && typeof el.querySelectorAll === "function") {
        for (const im of el.querySelectorAll("img")) used.add(im);
      }
    };

    for (const tr of trace) {
      const trTag = String(tr.tag || "").toLowerCase();
      const trPath = String(tr.dom_path || "").toLowerCase();
      if (trTag === "table") {
        const needle = typeof R.normalizeTableGfmText === "function" ? R.normalizeTableGfmText(tr.preview_text) : "";
        if (needle.length < 2) continue;
        const needlePrefix = needle.slice(0, Math.min(24, needle.length));
        const needleCompact = needle.replace(/\s+/g, "").slice(0, 24);
        for (const el of candidates) {
          if (used.has(el) || el.tagName.toLowerCase() !== "table") continue;
          const txt = typeof R.normalizeTableElementText === "function" ? R.normalizeTableElementText(el) : "";
          const txtCompact = txt.replace(/\s+/g, "");
          if (
            (txt && (txt.startsWith(needlePrefix) || txt.includes(needlePrefix))) ||
            (needleCompact.length >= 2 &&
              txtCompact &&
              (txtCompact.startsWith(needleCompact) || txtCompact.includes(needleCompact)))
          ) {
            markMatch(el, tr);
            break;
          }
        }
        continue;
      }

      const isMediaTrace =
        trTag === "figure" ||
        trTag === "img" ||
        /(?:^|[>\s])(figure|img)$/.test(trPath) ||
        String(tr.reason || "").toLowerCase().includes("media");
      if (isMediaTrace) {
        const needleLower = String(tr.preview_text || "")
          .replace(/\.\.\.$/, "")
          .replace(/\s+/g, " ")
          .trim()
          .toLowerCase();
        if (needleLower.length >= 1) {
          const wantImgFirst = trTag === "img" || (/(?:^|[>\s])img$/.test(trPath) && trTag !== "figure");
          const preferOrder = wantImgFirst ? ["img", "figure"] : ["figure", "img"];
          let matched = false;
          for (const targetTag of preferOrder) {
            for (const el of candidates) {
              if (used.has(el) || el.tagName.toLowerCase() !== targetTag) continue;
              if (targetTag === "figure") {
                const fTxt = String(el.innerText !== undefined ? el.innerText : el.textContent || "")
                  .replace(/\s+/g, " ")
                  .trim()
                  .toLowerCase();
                const prefix = needleLower.slice(0, Math.min(24, needleLower.length));
                const imgs = typeof el.querySelectorAll === "function" ? Array.from(el.querySelectorAll("img")) : [];
                const fTxtMatches =
                  needleLower.length === 1
                    ? fTxt === needleLower
                    : Boolean(fTxt && (fTxt.startsWith(prefix) || fTxt.includes(prefix)));
                if (fTxtMatches || imgs.some((im) => matchesImgElement(im, needleLower))) {
                  markMatch(el, tr);
                  matched = true;
                  break;
                }
              } else if (matchesImgElement(el, needleLower)) {
                const fig = !wantImgFirst && typeof el.closest === "function" ? el.closest("figure") : null;
                markMatch(fig && !used.has(fig) ? fig : el, tr);
                matched = true;
                break;
              }
            }
            if (matched) break;
          }
        }
        continue;
      }

      const needle = norm(tr.preview_text).replace(/\.\.\.$/, "");
      if (needle.length < 4) continue;
      for (const el of candidates) {
        if (used.has(el)) continue;
        const elTag = el.tagName.toLowerCase();
        if (elTag === "table" || elTag === "figure" || elTag === "img") continue;
        if (elTag === "div") {
          if (el.children.length > 4) continue;
          if (typeof el.querySelectorAll === "function" &&
              el.querySelectorAll("p,h1,h2,h3,h4,h5,h6,article,main,section,table,pre,ul,ol").length > 0) {
            continue;
          }
        }
        const txt = norm(el.innerText !== undefined ? el.innerText : el.textContent);
        if (txt && txt.startsWith(needle.slice(0, Math.min(24, needle.length)))) {
          markMatch(el, tr);
          break;
        }
      }
    }
  }

  function focusLiveBlock(blockIndex) {
    const target = traceElementMap.get(blockIndex);
    if (!target) return;
    document.querySelectorAll("[data-sentinel-live-focus]").forEach((el) => {
      el.removeAttribute("data-sentinel-live-focus");
    });
    target.setAttribute("data-sentinel-live-focus", "1");
    if (typeof target.scrollIntoView === "function") {
      target.scrollIntoView({ behavior: "smooth", block: "center" });
    }
  }

  function stopUrlWatch() {
    if (urlWatchTimer !== null) { clearInterval(urlWatchTimer); urlWatchTimer = null; }
    if (refreshTimer !== null) { clearTimeout(refreshTimer); refreshTimer = null; }
  }

  function scheduleLiveRefresh(delayMs) {
    if (!currentMode) return;
    if (refreshTimer !== null) clearTimeout(refreshTimer);
    refreshTimer = setTimeout(() => {
      refreshTimer = null;
      if (currentMode) runPurify(currentMode).catch(() => {});
    }, delayMs);
  }

  function startUrlWatch() {
    stopUrlWatch();
    lastObservedHref = location.href;
    if (typeof setInterval !== "function") return;
    urlWatchTimer = setInterval(() => {
      if (!currentMode) { stopUrlWatch(); return; }
      if (location.href !== lastObservedHref) {
        lastObservedHref = location.href;
        scheduleLiveRefresh(350);
      }
    }, 450);
  }

  function closeOverlay() {
    const existing = document.getElementById(ROOT_ID);
    if (existing) existing.remove();
    clearLiveXray();
    clearSplitLayout();
    stopUrlWatch();
    currentMode = null;
    writeSessionMode(null);
  }

  function persistPreferredAutoMode(mode) {
    if (!chrome.storage || !chrome.storage.local || typeof chrome.storage.local.get !== "function") {
      return;
    }
    chrome.storage.local.get(["autoDomains"]).then((stored) => {
      const domains = (stored && stored.autoDomains) || {};
      if (domains[location.hostname]) {
        domains[location.hostname] = mode;
        if (typeof chrome.storage.local.set === "function") {
          chrome.storage.local.set({ autoDomains: domains }).catch(() => {});
        }
      }
    }).catch(() => {});
  }

  function renderShadowOverlay(data, mode) {
    const old = document.getElementById(ROOT_ID);
    if (old) old.remove();
    currentMode = mode;
    lastResult = data;
    writeSessionMode(mode);
    persistPreferredAutoMode(mode);
    startUrlWatch();

    const mediaSnap = snapshotLiveMediaState();
    if (mode === "split") {
      applySplitLayout();
      applyLiveXray(data.trace);
      guardLiveMediaPlayback(mediaSnap, false);
    } else {
      clearSplitLayout();
      clearLiveXray();
      guardLiveMediaPlayback(mediaSnap, true);
    }

    const host = document.createElement("div");
    host.id = ROOT_ID;
    host.style.position = "fixed";
    host.style.zIndex = "2147483647";
    host.style.top = "0";
    host.style.right = "0";
    host.style.bottom = "0";
    host.style.left = mode === "reader" ? "0" : "auto";
    host.style.width = mode === "reader" ? "100vw" : (splitWidthPct + "vw");

    const shadow = host.attachShadow({ mode: "open" });
    const style = document.createElement("style");
    style.textContent = R.SHADOW_STYLES || "";
    shadow.appendChild(style);

    const shell = document.createElement("div");
    shell.className = "shell";

    if (mode === "split") {
      const resizer = document.createElement("div");
      resizer.className = "resizer";
      resizer.title = "拖动调整左右比例（双击恢复 50/50）";
      resizer.addEventListener("dblclick", () => setSplitWidthPct(DEFAULT_SPLIT_PCT));
      resizer.addEventListener("mousedown", (ev) => {
        if (ev && ev.preventDefault) ev.preventDefault();
        const onMove = (mev) => {
          const vw = window.innerWidth || 0;
          if (vw <= 0) return;
          const rightPx = vw - mev.clientX;
          setSplitWidthPct((rightPx / vw) * 100);
        };
        const onUp = () => {
          window.removeEventListener("mousemove", onMove);
          window.removeEventListener("mouseup", onUp);
        };
        window.addEventListener("mousemove", onMove);
        window.addEventListener("mouseup", onUp);
      });
      shell.appendChild(resizer);
    }

    const bar = document.createElement("div");
    bar.className = "bar";

    const brandCluster = document.createElement("div");
    brandCluster.className = "brand-cluster";
    const gem = document.createElement("span");
    gem.className = "brand-gem";
    gem.textContent = "✦";
    const leftLabel = document.createElement("span");
    leftLabel.className = "title-tag";
    leftLabel.textContent = mode === "reader" ? "Cherry-MD 纯净阅读" : "Cherry-MD AI 透视";
    brandCluster.appendChild(gem);
    brandCluster.appendChild(leftLabel);

    if (data && data.document_decision) {
      const dd = data.document_decision;
      const pill = document.createElement("span");
      pill.className = "ai-pill" + (dd.worth_retaining ? "" : " muted");
      pill.textContent =
        (dd.worth_retaining ? "值得留存 " : "非正文页 ") +
        (Number(dd.keep_prob || 0) * 100).toFixed(1) + "%";
      brandCluster.appendChild(pill);
    }

    const controls = document.createElement("div");
    controls.className = "controls";

    const mkBtn = (label, cls, onClick) => {
      const b = document.createElement("button");
      b.type = "button";
      b.className = "btn" + (cls ? " " + cls : "");
      b.textContent = label;
      b.addEventListener("click", onClick);
      return b;
    };

    if (mode === "split") {
      controls.appendChild(
        mkBtn(xrayActive ? "透视: 开" : "透视: 关", xrayActive ? "active" : "", () => {
          xrayActive = !xrayActive;
          applyLiveXray(data.trace);
          renderShadowOverlay(data, "split");
        })
      );
      controls.appendChild(mkBtn("全屏阅读", "", () => renderShadowOverlay(data, "reader")));
    } else {
      controls.appendChild(mkBtn("原地分屏", "", () => renderShadowOverlay(data, "split")));
    }

    controls.appendChild(
      mkBtn(readerTheme === "dark" ? "☀ 浅色" : "☾ 夜读", "", toggleReaderTheme)
    );
    controls.appendChild(mkBtn("工作台 ↗", "", () => { runPurify("stash").catch(() => {}); }));
    controls.appendChild(mkBtn("刷新", "", () => { runPurify(currentMode || mode).catch(() => {}); }));

    const copyBtn = mkBtn("复制 MD", "primary", () => {
      if (navigator && navigator.clipboard && typeof navigator.clipboard.writeText === "function") {
        navigator.clipboard.writeText(data.content_markdown || "");
      }
      copyBtn.textContent = "✓ 已复制";
      copyBtn.className = "btn copied";
      setTimeout(() => {
        copyBtn.textContent = "复制 MD";
        copyBtn.className = "btn primary";
      }, 1400);
    });
    controls.appendChild(copyBtn);
    controls.appendChild(mkBtn("✕", "", closeOverlay));

    bar.appendChild(brandCluster);
    bar.appendChild(controls);
    shell.appendChild(bar);

    const trace = Array.isArray(data.trace) ? data.trace : [];
    let keptCount = 0;
    let prunedCount = 0;
    for (const tr of trace) {
      if (tr.kept) keptCount++;
      else prunedCount++;
    }

    const tabBar = document.createElement("div");
    tabBar.className = "tabs";
    const tabGroup = document.createElement("div");
    tabGroup.className = "tab-group";
    for (const [id, label] of [
      ["reader", "纯净阅读"],
      ["markdown", "Markdown"],
      ["trace", "AI 决策流 (" + prunedCount + " 剔 / " + keptCount + " 留)"],
      ["json", "JSON"],
    ]) {
      const tb = document.createElement("button");
      tb.type = "button";
      tb.className = "tab-btn" + (activeTab === id ? " active" : "");
      tb.textContent = label;
      tb.addEventListener("click", () => {
        activeTab = id;
        renderShadowOverlay(data, mode);
      });
      tabGroup.appendChild(tb);
    }
    tabBar.appendChild(tabGroup);
    shell.appendChild(tabBar);

    if (typeof R.renderKpiBar === "function") {
      shell.appendChild(R.renderKpiBar(data));
    }

    const body = document.createElement("div");
    body.className = "body";

    if (activeTab === "markdown") {
      const pre = document.createElement("pre");
      pre.className = "raw-out";
      pre.textContent = data.content_markdown || "";
      body.appendChild(pre);
    } else if (activeTab === "json") {
      const pre = document.createElement("pre");
      pre.className = "raw-out";
      const summary = Object.assign({}, data, {
        annotated_html: "[" + String((data.annotated_html || "").length) + " chars]",
      });
      pre.textContent = JSON.stringify(summary, null, 2);
      body.appendChild(pre);
    } else if (activeTab === "trace") {
      if (typeof R.renderTraceTab === "function") {
        R.renderTraceTab(body, trace, (blockIndex) => {
          if (mode !== "split") renderShadowOverlay(data, "split");
          focusLiveBlock(blockIndex);
        });
      }
    } else {
      const card = document.createElement("article");
      card.className = "card" + (readerTheme === "dark" ? " dark-reader" : "");
      if (typeof R.renderReaderBody === "function") {
        R.renderReaderBody(card, data, mode === "split" ? focusLiveBlock : null, mkBtn);
      }
      if (typeof R.renderPagerBar === "function") {
        const livePager =
          typeof R.findLivePaginationControls === "function"
            ? R.findLivePaginationControls(ROOT_ID)
            : { prev: null, toc: null, next: null };
        R.renderPagerBar(
          card,
          data,
          livePager,
          () => writeSessionMode(currentMode || mode),
          (liveEl) => {
            writeSessionMode(currentMode || mode);
            if (typeof liveEl.click === "function") liveEl.click();
            scheduleLiveRefresh(450);
          }
        );
      }
      body.appendChild(card);
    }

    shell.appendChild(body);
    shadow.appendChild(shell);
    document.documentElement.appendChild(host);
  }

  async function runPurify(mode) {
    if (mode === "toggle-split") {
      if (currentMode === "split") {
        closeOverlay();
        return { ok: true };
      }
      mode = "split";
    }
    const html = captureLiveDomHtml();
    if (mode === "stash") {
      return await chrome.runtime.sendMessage({
        type: "sentinel_stash_and_open",
        html,
        url: location.href,
      });
    }
    if (mode === "extract-only") {
      const resp = await chrome.runtime.sendMessage({
        type: "sentinel_analyze",
        html,
        url: location.href,
        includeSnapshot: false,
      });
      if (!resp || !resp.ok) {
        throw new Error((resp && resp.error) || "WASM engine unavailable");
      }
      return {
        ok: true,
        markdown: resp.data.content_markdown || "",
        title: resp.data.title || "",
        token_stats: resp.data.token_stats || {},
        engine_latency_ms: resp.data.engine_latency_ms || 0,
      };
    }
    const reqId = ++purifySeq;
    const resp = await chrome.runtime.sendMessage({
      type: "sentinel_analyze",
      html,
      url: location.href,
      includeSnapshot: false,
    });
    if (reqId !== purifySeq) {
      return { ok: true, stale: true };
    }
    if (!resp || !resp.ok) {
      throw new Error((resp && resp.error) || "WASM engine unavailable");
    }
    if (typeof console !== "undefined" && typeof console.info === "function") {
      const tr = Array.isArray(resp.data && resp.data.trace) ? resp.data.trace : [];
      const kept = tr.filter((x) => x && x.kept).length;
      console.info(
        "[Cherry-MD] 提炼完成",
        { mode, latency_ms: resp.data.engine_latency_ms, kept, pruned: tr.length - kept }
      );
    }
    renderShadowOverlay(resp.data, mode === "reader" ? "reader" : "split");
    return { ok: true };
  }

  if (typeof window.addEventListener === "function") {
    const onUrlChange = () => {
      if (currentMode && location.href !== lastObservedHref) {
        lastObservedHref = location.href;
        scheduleLiveRefresh(350);
      }
    };
    window.addEventListener("popstate", onUrlChange);
    window.addEventListener("hashchange", onUrlChange);
    window.addEventListener("resize", () => {
      if (currentMode === "split") setSplitWidthPct(splitWidthPct);
    });
  }

  chrome.runtime.onMessage.addListener((message, _sender, sendResponse) => {
    if (!message) return false;
    if (message.type === "sentinel_ping") {
      sendResponse({ ok: true, mode: currentMode, hasResult: Boolean(lastResult) });
      return false;
    }
    if (message.type === "sentinel_run_mode") {
      runPurify(message.mode || "split")
        .then((res) => sendResponse(res))
        .catch((err) => sendResponse({ ok: false, error: String(err && err.message ? err.message : err) }));
      return true;
    }
    return false;
  });

  const savedSessionMode = readSessionMode();
  if (savedSessionMode) {
    runPurify(savedSessionMode).catch(() => {});
  } else {
    chrome.storage.local.get(["autoDomains"]).then((stored) => {
      const domains = stored.autoDomains || {};
      const pref = domains[location.hostname];
      if (pref === "split" || pref === "reader") {
        runPurify(pref).catch(() => {});
      } else if (pref) {
        runPurify("reader").catch(() => {});
      }
    }).catch(() => {});
  }
})();
