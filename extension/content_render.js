(() => {
  if (window.__SENTINEL_RENDER__) {
    return;
  }

  const SAFE_BLOCK_TAGS = new Set([
    "article", "section", "h1", "h2", "h3", "h4", "h5", "h6", "p", "ul", "ol", "li",
    "blockquote", "figure", "figcaption", "dl", "dt", "dd", "details", "summary", "hr", "div",
  ]);
  const SAFE_TABLE_TAGS = new Set(["table", "thead", "tbody", "tfoot", "tr", "th", "td"]);
  const SAFE_INLINE_TAGS = new Set([
    "strong", "b", "em", "i", "del", "s", "code", "kbd", "samp", "sup", "sub", "br", "span",
  ]);
  const DROP_SUBTREE_TAGS = new Set([
    "script", "style", "iframe", "object", "embed", "svg", "noscript", "template",
    "form", "input", "textarea", "button", "select", "meta", "link", "base",
    "video", "audio", "source", "track",
  ]);

  const SHADOW_STYLES = `
    :host {
      all: initial;
      font-family: "Inter", -apple-system, BlinkMacSystemFont, "SF Pro Text", "PingFang SC", "Hiragino Sans GB", "Microsoft YaHei", sans-serif;
      -webkit-font-smoothing: antialiased;
    }
    * { box-sizing: border-box; }
    .shell {
      position: relative;
      height: 100vh;
      display: flex;
      flex-direction: column;
      background-color: #09090b;
      background-image:
        radial-gradient(120% 55% at 15% 0%, rgba(244, 63, 94, 0.14), transparent 58%),
        radial-gradient(90% 50% at 90% 10%, rgba(139, 92, 246, 0.11), transparent 62%);
      color: #fafafa;
      border-left: 1px solid rgba(255, 255, 255, 0.10);
      box-shadow: -16px 0 48px rgba(0, 0, 0, 0.62);
    }
    .resizer {
      position: absolute;
      left: -5px;
      top: 0;
      bottom: 0;
      width: 10px;
      cursor: col-resize;
      z-index: 30;
      display: flex;
      align-items: center;
      justify-content: center;
    }
    .resizer::after {
      content: "";
      width: 4px;
      height: 44px;
      border-radius: 999px;
      background: rgba(255, 255, 255, 0.22);
      transition: all 0.18s ease;
    }
    .resizer:hover::after {
      height: 76px;
      background: linear-gradient(180deg, #f43f5e, #8b5cf6);
      box-shadow: 0 0 14px rgba(244, 63, 94, 0.72);
    }
    .bar {
      padding: 10px 16px;
      background: rgba(15, 15, 20, 0.84);
      backdrop-filter: blur(20px) saturate(160%);
      border-bottom: 1px solid rgba(255, 255, 255, 0.08);
      display: flex;
      flex-wrap: wrap;
      gap: 8px;
      align-items: center;
      justify-content: space-between;
    }
    .brand-cluster {
      display: flex;
      align-items: center;
      gap: 8px;
      min-width: 0;
    }
    .brand-gem {
      width: 22px;
      height: 22px;
      border-radius: 7px;
      background: linear-gradient(135deg, #f43f5e 0%, #e11d48 50%, #8b5cf6 100%);
      display: inline-flex;
      align-items: center;
      justify-content: center;
      font-size: 12px;
      color: #ffffff;
      box-shadow: 0 4px 12px -2px rgba(244, 63, 94, 0.55);
      flex-shrink: 0;
    }
    .title-tag {
      font-weight: 700;
      font-size: 13px;
      letter-spacing: -0.015em;
      color: #fafafa;
      white-space: nowrap;
    }
    .ai-pill {
      display: inline-flex;
      align-items: center;
      gap: 5px;
      padding: 2px 8px;
      border-radius: 999px;
      font-size: 11px;
      font-weight: 600;
      font-variant-numeric: tabular-nums;
      background: rgba(16, 185, 129, 0.13);
      border: 1px solid rgba(16, 185, 129, 0.30);
      color: #6ee7b7;
      white-space: nowrap;
    }
    .ai-pill.muted {
      background: rgba(244, 63, 94, 0.13);
      border-color: rgba(244, 63, 94, 0.30);
      color: #fda4af;
    }
    .controls {
      display: flex;
      gap: 6px;
      flex-wrap: wrap;
      align-items: center;
    }
    .tabs {
      padding: 8px 16px;
      background: rgba(12, 12, 16, 0.72);
      border-bottom: 1px solid rgba(255, 255, 255, 0.06);
      display: flex;
      gap: 10px;
      flex-wrap: wrap;
      align-items: center;
      justify-content: space-between;
    }
    .tab-group {
      display: inline-flex;
      gap: 3px;
      padding: 3px;
      border-radius: 10px;
      background: rgba(255, 255, 255, 0.045);
      border: 1px solid rgba(255, 255, 255, 0.07);
      flex-wrap: wrap;
    }
    .tab-btn {
      background: transparent;
      color: #a1a1aa;
      border: 1px solid transparent;
      border-radius: 7px;
      padding: 4px 11px;
      font-size: 11.5px;
      font-weight: 500;
      cursor: pointer;
      transition: all 0.15s ease;
      font-family: inherit;
    }
    .tab-btn:hover { color: #fafafa; background: rgba(255, 255, 255, 0.05); }
    .tab-btn.active {
      background: rgba(255, 255, 255, 0.11);
      border-color: rgba(255, 255, 255, 0.14);
      color: #ffffff;
      font-weight: 600;
      box-shadow: 0 2px 8px rgba(0, 0, 0, 0.28);
    }
    .kpi {
      padding: 7px 16px;
      background: rgba(9, 9, 11, 0.82);
      border-bottom: 1px solid rgba(255, 255, 255, 0.06);
      font-size: 11px;
      color: #a1a1aa;
      display: flex;
      gap: 8px;
      flex-wrap: wrap;
      align-items: center;
      font-variant-numeric: tabular-nums;
    }
    .kpi-chip {
      display: inline-flex;
      align-items: center;
      gap: 5px;
      padding: 3px 9px;
      border-radius: 999px;
      background: rgba(255, 255, 255, 0.04);
      border: 1px solid rgba(255, 255, 255, 0.075);
    }
    .kpi-chip strong { color: #34d399; font-weight: 600; }
    .kpi-chip.violet strong { color: #c4b5fd; }
    .kpi-chip.rose strong { color: #fda4af; }
    .btn {
      background: rgba(255, 255, 255, 0.055);
      color: #e4e4e7;
      border: 1px solid rgba(255, 255, 255, 0.095);
      border-radius: 8px;
      padding: 5px 10px;
      font-size: 11.5px;
      font-weight: 500;
      cursor: pointer;
      transition: all 0.15s ease;
      font-family: inherit;
    }
    .btn:hover {
      background: rgba(255, 255, 255, 0.11);
      border-color: rgba(244, 63, 94, 0.45);
      color: #ffffff;
    }
    .btn.primary {
      background: linear-gradient(135deg, #f43f5e 0%, #e11d48 52%, #8b5cf6 100%);
      border-color: rgba(255, 255, 255, 0.18);
      color: #ffffff;
      font-weight: 600;
      box-shadow: 0 4px 14px -4px rgba(244, 63, 94, 0.55);
    }
    .btn.primary:hover { filter: brightness(1.08); }
    .btn.active {
      background: rgba(16, 185, 129, 0.16);
      border-color: rgba(16, 185, 129, 0.42);
      color: #6ee7b7;
    }
    .btn.copied {
      background: rgba(16, 185, 129, 0.22);
      border-color: rgba(16, 185, 129, 0.55);
      color: #a7f3d0;
    }
    .body {
      flex: 1;
      overflow-y: auto;
      padding: 20px;
      background: transparent;
    }
    .card {
      max-width: 800px;
      margin: 0 auto;
      background: #fcfcfd;
      color: #18181b;
      border: 1px solid rgba(255, 255, 255, 0.16);
      border-radius: 16px;
      padding: 28px 32px;
      line-height: 1.8;
      font-size: 15.5px;
      box-shadow: 0 24px 60px -18px rgba(0, 0, 0, 0.55);
      overflow-wrap: anywhere;
      transition: background 0.2s ease, color 0.2s ease;
    }
    .card.dark-reader {
      background: #121217;
      color: #e4e4e7;
      border: 1px solid rgba(255, 255, 255, 0.09);
      box-shadow: 0 24px 60px -18px rgba(0, 0, 0, 0.72);
    }
    .card h1 {
      margin: 0 0 10px;
      font-size: 25px;
      font-weight: 750;
      letter-spacing: -0.025em;
      line-height: 1.28;
      color: inherit;
    }
    .card h2 { font-size: 19px; letter-spacing: -0.015em; margin: 24px 0 10px; }
    .card h3 { font-size: 16.5px; margin: 20px 0 8px; }
    .meta {
      font-size: 12.5px;
      color: #71717a;
      margin-bottom: 18px;
      padding-bottom: 12px;
      border-bottom: 1px solid #e4e4e7;
    }
    .card.dark-reader .meta {
      color: #a1a1aa;
      border-bottom-color: rgba(255, 255, 255, 0.09);
    }
    .blk-hit { cursor: pointer; border-radius: 6px; padding: 2px 4px; transition: background 0.15s ease; }
    .blk-hit:hover { background: rgba(244, 63, 94, 0.09); }
    .card.dark-reader .blk-hit:hover { background: rgba(244, 63, 94, 0.15); }
    .card code {
      background: #f4f4f5;
      color: #be123c;
      padding: 2px 6px;
      border-radius: 5px;
      font-family: "JetBrains Mono", "SF Mono", ui-monospace, Menlo, monospace;
      font-size: 0.87em;
    }
    .card.dark-reader code {
      background: rgba(255, 255, 255, 0.08);
      color: #fda4af;
    }
    .card kbd {
      background: #f4f4f5;
      border: 1px solid #d4d4d8;
      border-bottom-width: 2px;
      border-radius: 5px;
      padding: 1px 6px;
      font-family: ui-monospace, Menlo, monospace;
      font-size: 0.84em;
    }
    .card.dark-reader kbd {
      background: #1f1f27;
      border-color: #3f3f46;
      color: #f4f4f5;
    }
    .card a { color: #e11d48; text-decoration: underline; text-underline-offset: 3px; text-decoration-color: rgba(225, 29, 72, 0.35); }
    .card a:hover { color: #be123c; text-decoration-color: #be123c; }
    .card.dark-reader a { color: #fda4af; text-decoration-color: rgba(253, 164, 175, 0.4); }
    .card ul, .card ol { margin: 10px 0; padding-left: 24px; }
    .card li { margin: 5px 0; }
    .card dl { margin: 12px 0; }
    .card dt { font-weight: 700; margin-top: 8px; }
    .card dd { margin: 4px 0 8px 20px; color: #52525b; }
    .card.dark-reader dd { color: #a1a1aa; }
    .card details { margin: 12px 0; border: 1px solid #e4e4e7; border-radius: 10px; padding: 10px 14px; background: #f8fafc; }
    .card.dark-reader details { border-color: rgba(255, 255, 255, 0.1); background: rgba(255, 255, 255, 0.03); }
    .card summary { cursor: pointer; font-weight: 600; }
    .card hr { border: none; border-top: 1px solid #e4e4e7; margin: 20px 0; }
    .card.dark-reader hr { border-top-color: rgba(255, 255, 255, 0.09); }
    .card figure {
      margin: 18px 0;
      border: 1px solid #e4e4e7;
      border-radius: 12px;
      padding: 12px;
      background: #f8fafc;
      text-align: center;
    }
    .card.dark-reader figure {
      border-color: rgba(255, 255, 255, 0.09);
      background: rgba(255, 255, 255, 0.03);
    }
    .card figure img, .card img {
      max-width: 100%;
      height: auto;
      border-radius: 8px;
      display: block;
      margin: 0 auto;
    }
    .card figcaption { font-size: 12px; color: #71717a; margin-top: 8px; text-align: center; }
    .card.dark-reader figcaption { color: #a1a1aa; }
    .card .sentinel-demo {
      margin: 14px 0;
      padding: 12px 14px;
      border: 1px dashed #a1a1aa;
      border-radius: 10px;
      background: rgba(139, 92, 246, 0.05);
    }
    .card .sentinel-math {
      background: rgba(139, 92, 246, 0.10);
      color: #6d28d9;
      border: 1px solid rgba(139, 92, 246, 0.25);
      padding: 1px 6px;
      border-radius: 5px;
    }
    .card.dark-reader .sentinel-math {
      background: rgba(139, 92, 246, 0.18);
      color: #ddd6fe;
      border-color: rgba(167, 139, 250, 0.35);
    }
    .card .sentinel-math-block {
      margin: 14px 0;
      padding: 12px 16px;
      background: rgba(139, 92, 246, 0.08);
      border: 1px solid rgba(139, 92, 246, 0.24);
      border-radius: 10px;
      overflow-x: auto;
      font-family: "JetBrains Mono", ui-monospace, Menlo, monospace;
    }
    .card blockquote {
      border-left: 3px solid #f43f5e;
      margin: 14px 0;
      padding: 10px 16px;
      border-radius: 0 10px 10px 0;
      background: linear-gradient(90deg, rgba(244, 63, 94, 0.07), rgba(139, 92, 246, 0.03));
      color: #3f3f46;
    }
    .card.dark-reader blockquote {
      background: linear-gradient(90deg, rgba(244, 63, 94, 0.14), rgba(139, 92, 246, 0.05));
      color: #e4e4e7;
    }
    .s-table, .clean-table {
      width: 100%;
      border-collapse: separate;
      border-spacing: 0;
      margin: 16px 0;
      font-size: 13px;
      border: 1px solid #e4e4e7;
      border-radius: 10px;
      overflow: hidden;
    }
    .s-table th, .s-table td, .clean-table th, .clean-table td {
      border-bottom: 1px solid #e4e4e7;
      border-right: 1px solid #e4e4e7;
      padding: 8px 11px;
      text-align: left;
    }
    .s-table th:last-child, .s-table td:last-child, .clean-table th:last-child, .clean-table td:last-child { border-right: none; }
    .s-table tr:last-child td, .clean-table tr:last-child td { border-bottom: none; }
    .s-table th, .clean-table th { background: #f4f4f5; font-weight: 600; }
    .card.dark-reader .s-table, .card.dark-reader .clean-table { border-color: rgba(255, 255, 255, 0.10); }
    .card.dark-reader .s-table th, .card.dark-reader .s-table td,
    .card.dark-reader .clean-table th, .card.dark-reader .clean-table td { border-color: rgba(255, 255, 255, 0.08); }
    .card.dark-reader .s-table th, .card.dark-reader .clean-table th { background: rgba(255, 255, 255, 0.05); color: #fafafa; }
    .code-box {
      margin: 16px 0;
      border-radius: 12px;
      overflow: hidden;
      background: #0c0c10;
      border: 1px solid rgba(255, 255, 255, 0.09);
      color: #e4e4e7;
      box-shadow: 0 8px 24px -10px rgba(0, 0, 0, 0.45);
    }
    .code-head {
      display: flex;
      justify-content: space-between;
      align-items: center;
      padding: 7px 12px;
      background: rgba(255, 255, 255, 0.04);
      border-bottom: 1px solid rgba(255, 255, 255, 0.06);
      font-size: 11px;
      font-weight: 600;
      letter-spacing: 0.03em;
      text-transform: uppercase;
      color: #a1a1aa;
    }
    .code-box pre {
      margin: 0;
      padding: 14px;
      overflow-x: auto;
      font-family: "JetBrains Mono", "SF Mono", ui-monospace, Menlo, monospace;
      font-size: 12.5px;
      line-height: 1.6;
    }
    .code-box code { background: transparent !important; color: #f4f4f5 !important; padding: 0; }
    .imgs { display: grid; grid-template-columns: repeat(auto-fill, minmax(200px, 1fr)); gap: 12px; margin-top: 16px; }
    .imgs img { max-width: 100%; border-radius: 10px; border: 1px solid #e4e4e7; }
    .pager {
      display: flex;
      justify-content: space-between;
      gap: 8px;
      margin-top: 24px;
      padding-top: 16px;
      border-top: 1px solid #e4e4e7;
      flex-wrap: wrap;
    }
    .card.dark-reader .pager { border-top-color: rgba(255, 255, 255, 0.09); }
    .pager a, .pager button {
      color: #e11d48;
      text-decoration: none;
      font-weight: 600;
      padding: 7px 14px;
      border: 1px solid rgba(244, 63, 94, 0.28);
      border-radius: 9px;
      background: rgba(244, 63, 94, 0.06);
      cursor: pointer;
      font-size: 12.5px;
      transition: all 0.15s ease;
    }
    .pager a:hover, .pager button:hover {
      background: rgba(244, 63, 94, 0.14);
      border-color: rgba(244, 63, 94, 0.55);
    }
    .card.dark-reader .pager a, .card.dark-reader .pager button {
      color: #fda4af;
      background: rgba(244, 63, 94, 0.12);
    }
    .raw-out {
      margin: 0;
      white-space: pre-wrap;
      word-break: break-word;
      font-family: "JetBrains Mono", "SF Mono", ui-monospace, Menlo, monospace;
      font-size: 12.5px;
      line-height: 1.65;
      color: #e4e4e7;
      background: #111116;
      padding: 16px 18px;
      border-radius: 12px;
      border: 1px solid rgba(255, 255, 255, 0.085);
    }
    .trace-item {
      border: 1px solid rgba(255, 255, 255, 0.075);
      border-left: 3px solid #f43f5e;
      border-radius: 10px;
      padding: 10px 12px;
      margin-bottom: 8px;
      background: rgba(255, 255, 255, 0.03);
      cursor: pointer;
      font-size: 12px;
      color: #d4d4d8;
      transition: background 0.15s ease, border-color 0.15s ease;
    }
    .trace-item:hover { background: rgba(255, 255, 255, 0.065); }
    .trace-item.kept { border-left-color: #10b981; }
    .trace-meta {
      display: flex;
      justify-content: space-between;
      color: #a1a1aa;
      margin-bottom: 5px;
      gap: 8px;
      font-variant-numeric: tabular-nums;
    }
    .badge {
      padding: 2px 7px;
      border-radius: 999px;
      font-weight: 700;
      font-size: 10.5px;
      letter-spacing: 0.02em;
    }
    .badge.kept { background: rgba(16, 185, 129, 0.16); color: #6ee7b7; border: 1px solid rgba(16, 185, 129, 0.28); }
    .badge.pruned { background: rgba(244, 63, 94, 0.15); color: #fda4af; border: 1px solid rgba(244, 63, 94, 0.28); }
  `;

  function isSafeHttpUrl(raw) {
    return /^https?:\/\//i.test(String(raw || "").trim());
  }

  function defaultMkBtn(label, cls, onClick) {
    const b = document.createElement("button");
    b.type = "button";
    b.className = "btn" + (cls ? " " + cls : "");
    b.textContent = label;
    b.addEventListener("click", onClick);
    return b;
  }

  function appendInline(parent, text) {
    const src = String(text || "");
    let i = 0;
    let plain = "";
    const flushPlain = () => {
      if (plain) {
        parent.appendChild(document.createTextNode(plain));
        plain = "";
      }
    };
    while (i < src.length) {
      if (src[i] !== "`") { plain += src[i++]; continue; }
      let ticks = 0;
      while (i + ticks < src.length && src[i + ticks] === "`") ticks++;
      let search = i + ticks;
      let closePos = -1;
      while (search < src.length) {
        const nextTick = src.indexOf("`", search);
        if (nextTick === -1) break;
        let run = 0;
        while (nextTick + run < src.length && src[nextTick + run] === "`") run++;
        if (run === ticks) { closePos = nextTick; break; }
        search = nextTick + run;
      }
      if (closePos === -1) { plain += src.slice(i, i + ticks); i += ticks; continue; }
      flushPlain();
      let inner = src.slice(i + ticks, closePos);
      if (inner.length >= 2 && inner.startsWith(" ") && inner.endsWith(" ") && /[^ ]/.test(inner)) {
        inner = inner.slice(1, -1);
      }
      const code = document.createElement("code");
      code.textContent = inner;
      parent.appendChild(code);
      i = closePos + ticks;
    }
    flushPlain();
  }

  function splitGfmRow(line) {
    let t = String(line || "").trim();
    if (t.startsWith("|")) t = t.slice(1);
    if (t.endsWith("|")) t = t.slice(0, -1);
    const out = [];
    let cur = "";
    for (let i = 0; i < t.length; i++) {
      if (t[i] === "\\" && i + 1 < t.length && t[i + 1] === "|") { cur += "|"; i++; }
      else if (t[i] === "|") { out.push(cur.trim()); cur = ""; }
      else { cur += t[i]; }
    }
    out.push(cur.trim());
    return out;
  }

  function buildTableEl(gfmText) {
    const lines = String(gfmText || "").split("\n").filter((l) => l.trim().length > 0);
    const table = document.createElement("table");
    table.className = "s-table";
    if (!lines.length) return table;
    const thead = document.createElement("thead");
    const hr = document.createElement("tr");
    for (const h of splitGfmRow(lines[0])) {
      const th = document.createElement("th");
      appendInline(th, h);
      hr.appendChild(th);
    }
    thead.appendChild(hr);
    table.appendChild(thead);
    const tbody = document.createElement("tbody");
    const start = lines.length >= 2 && lines[1].includes("---") ? 2 : 1;
    for (let i = start; i < lines.length; i++) {
      const tr = document.createElement("tr");
      for (const cell of splitGfmRow(lines[i])) {
        const td = document.createElement("td");
        cell.split("<br>").forEach((seg, idx) => {
          if (idx > 0) td.appendChild(document.createElement("br"));
          appendInline(td, seg);
        });
        tr.appendChild(td);
      }
      tbody.appendChild(tr);
    }
    table.appendChild(tbody);
    return table;
  }

  function normalizeTableGfmText(raw) {
    let s = String(raw || "");
    const truncated = s.endsWith("...");
    if (truncated) s = s.slice(0, -3);
    s = s.replace(/<br\s*\/?>/gi, " ");
    const tokens = [];
    let cur = "";
    for (let i = 0; i < s.length; i++) {
      if (s[i] === "\\" && i + 1 < s.length && s[i + 1] === "|") { cur += "|"; i++; }
      else if (s[i] === "|") {
        const t = cur.replace(/`/g, "").replace(/\s+/g, " ").trim();
        if (t && !/^:?-{3,}:?$/.test(t)) tokens.push(t);
        cur = "";
      } else { cur += s[i]; }
    }
    const last = cur.replace(/`/g, "").replace(/\s+/g, " ").trim();
    if (last && !/^:?-{3,}:?$/.test(last) && !(truncated && /^:?-{1,2}$/.test(last))) tokens.push(last);
    return tokens.join(" ").replace(/\s+/g, " ").trim().toLowerCase();
  }

  function normalizeTableElementText(el) {
    let raw = "";
    if (typeof el.querySelectorAll === "function") {
      const cells = el.querySelectorAll("th,td");
      if (cells && cells.length > 0) {
        const parts = [];
        for (const c of cells) {
          const t = String(c.innerText !== undefined ? c.innerText : c.textContent || "").replace(/\s+/g, " ").trim();
          if (t) parts.push(t);
        }
        raw = parts.join(" ");
      }
    }
    if (!raw) raw = String(el.innerText !== undefined ? el.innerText : el.textContent || "");
    return raw.replace(/`/g, "").replace(/\s+/g, " ").trim().toLowerCase();
  }

  function makeCopyCodeBtn(codeText, btnFactory) {
    let btnRef = null;
    btnRef = btnFactory("复制代码", "", (ev) => {
      if (ev && typeof ev.stopPropagation === "function") ev.stopPropagation();
      if (navigator && navigator.clipboard && typeof navigator.clipboard.writeText === "function") {
        navigator.clipboard.writeText(codeText);
      }
      if (btnRef) {
        btnRef.textContent = "✓ 已复制";
        setTimeout(() => {
          if (btnRef) btnRef.textContent = "复制代码";
        }, 1200);
      }
    });
    return btnRef;
  }

  function renderSanitizedCleanHtml(cleanHtml, onFocusBlock, mkBtn) {
    const btnFactory = typeof mkBtn === "function" ? mkBtn : defaultMkBtn;
    const root = document.createElement("div");
    root.className = "sentinel-clean-root";
    const srcHtml = String(cleanHtml || "").trim();
    if (!srcHtml || typeof DOMParser !== "function") return root;
    const parsed = new DOMParser().parseFromString(srcHtml, "text/html");
    const body = parsed && parsed.body;
    if (!body) return root;

    const bindBlockFocus = (targetEl, srcNode) => {
      const rawIdx = srcNode && typeof srcNode.getAttribute === "function" ? srcNode.getAttribute("data-sentinel-block") : null;
      if (rawIdx === null || !/^\d+$/.test(String(rawIdx).trim())) return;
      const idx = parseInt(rawIdx, 10);
      targetEl.setAttribute("data-sentinel-block", String(idx));
      if (typeof onFocusBlock === "function") {
        targetEl.className = (targetEl.className ? targetEl.className + " " : "") + "blk-hit";
        targetEl.addEventListener("click", (ev) => {
          const t = ev && ev.target;
          if (t && typeof t.closest === "function" && t.closest("a[href],button,summary")) return;
          if (ev && typeof ev.stopPropagation === "function") ev.stopPropagation();
          onFocusBlock(idx);
        });
      }
    };

    const appendChildren = (dest, srcNode) => {
      for (const ch of Array.from(srcNode.childNodes || [])) {
        if (ch.nodeType === 3) {
          dest.appendChild(document.createTextNode(ch.nodeValue !== undefined ? ch.nodeValue : (ch.textContent || "")));
        } else if (ch.nodeType === 1) {
          appendElement(dest, ch);
        }
      }
    };

    const appendElement = (dest, srcNode) => {
      const tag = String(srcNode.tagName || "").toLowerCase();
      if (!tag || DROP_SUBTREE_TAGS.has(tag)) return;

      if (tag === "pre") {
        const box = document.createElement("div");
        box.className = "code-box";
        const codeChild = Array.from(srcNode.childNodes || []).find(
          (c) => c.nodeType === 1 && String(c.tagName || "").toLowerCase() === "code"
        );
        const cls = codeChild && typeof codeChild.getAttribute === "function" ? String(codeChild.getAttribute("class") || "") : "";
        const m = cls.match(/\blanguage-([a-z0-9_+#.-]+)/i);
        const codeText = String(srcNode.textContent || "");
        const head = document.createElement("div"); head.className = "code-head";
        const lang = document.createElement("span"); lang.textContent = m ? m[1] : "code";
        head.appendChild(lang);
        head.appendChild(makeCopyCodeBtn(codeText, btnFactory));
        const pre = document.createElement("pre");
        const code = document.createElement("code"); code.textContent = codeText;
        pre.appendChild(code); box.appendChild(head); box.appendChild(pre);
        bindBlockFocus(box, srcNode);
        dest.appendChild(box);
        return;
      }

      if (tag === "a") {
        const href = String(srcNode.getAttribute("href") || "").trim();
        if (!isSafeHttpUrl(href)) { appendChildren(dest, srcNode); return; }
        const a = document.createElement("a");
        a.href = href; a.setAttribute("href", href);
        a.target = "_blank"; a.setAttribute("target", "_blank");
        a.rel = "noopener noreferrer"; a.setAttribute("rel", "noopener noreferrer");
        appendChildren(a, srcNode); bindBlockFocus(a, srcNode); dest.appendChild(a);
        return;
      }

      if (tag === "img") {
        const src = String(srcNode.getAttribute("src") || "").trim();
        if (!isSafeHttpUrl(src)) return;
        const img = document.createElement("img");
        img.loading = "lazy"; img.setAttribute("loading", "lazy");
        img.referrerPolicy = "no-referrer"; img.setAttribute("referrerpolicy", "no-referrer");
        img.src = src; img.setAttribute("src", src);
        const alt = String(srcNode.getAttribute("alt") || "");
        img.alt = alt; img.setAttribute("alt", alt);
        img.style.maxWidth = "100%"; img.style.height = "auto";
        bindBlockFocus(img, srcNode); dest.appendChild(img);
        return;
      }

      if (tag === "span") {
        const mathMode = String(srcNode.getAttribute("data-sentinel-math") || "").trim().toLowerCase();
        const isMath = mathMode === "inline" || mathMode === "display";
        const el = document.createElement(isMath ? "code" : "span");
        if (isMath) { el.className = "sentinel-math"; el.setAttribute("data-sentinel-math", mathMode); }
        appendChildren(el, srcNode); bindBlockFocus(el, srcNode); dest.appendChild(el);
        return;
      }

      if (SAFE_BLOCK_TAGS.has(tag) || SAFE_TABLE_TAGS.has(tag) || SAFE_INLINE_TAGS.has(tag)) {
        const el = document.createElement(tag);
        if (tag === "table") {
          el.className = "s-table clean-table";
        } else if (tag === "ol") {
          const st = String(srcNode.getAttribute("start") || "").trim();
          if (/^\d+$/.test(st)) el.setAttribute("start", st);
        } else if (tag === "details") {
          el.open = true; el.setAttribute("open", "");
        } else if (tag === "div" || tag === "article") {
          const mathMode = String(srcNode.getAttribute("data-sentinel-math") || "").trim().toLowerCase();
          if (tag === "div" && (mathMode === "inline" || mathMode === "display")) {
            el.className = "sentinel-math-block"; el.setAttribute("data-sentinel-math", mathMode);
          } else {
            const safeClasses = String(srcNode.getAttribute("class") || "")
              .split(/\s+/)
              .filter((c) => c === "sentinel-demo" || c === "sentinel-main");
            if (safeClasses.length) el.className = safeClasses.join(" ");
          }
        } else if (tag === "th" || tag === "td") {
          for (const attr of ["colspan", "rowspan"]) {
            const val = String(srcNode.getAttribute(attr) || "").trim();
            if (/^\d+$/.test(val)) {
              const n = parseInt(val, 10);
              if (n >= 1 && n <= 32) el.setAttribute(attr, String(n));
            }
          }
        }
        if (tag !== "br" && tag !== "hr") appendChildren(el, srcNode);
        bindBlockFocus(el, srcNode); dest.appendChild(el);
        return;
      }

      appendChildren(dest, srcNode);
    };

    appendChildren(root, body);
    return root;
  }

  function renderReaderBody(card, data, focusLiveBlock, mkBtn) {
    const btnFactory = typeof mkBtn === "function" ? mkBtn : defaultMkBtn;
    if (data && data.title) {
      const h1 = document.createElement("h1");
      h1.textContent = data.title;
      card.appendChild(h1);
    }
    const metaParts = [];
    if (data && data.author) metaParts.push("作者：" + data.author);
    if (data && data.published_at) metaParts.push("发布：" + data.published_at);
    if (data && data.language && data.language !== "unknown") metaParts.push("语言：" + data.language);
    if (metaParts.length) {
      const m = document.createElement("div");
      m.className = "meta";
      m.textContent = metaParts.join("  ·  ");
      card.appendChild(m);
    }

    if (data && data.clean_html && String(data.clean_html).trim()) {
      card.appendChild(renderSanitizedCleanHtml(data.clean_html, focusLiveBlock, btnFactory));
      return;
    }

    for (const blk of (data && data.blocks) || []) {
      if (!blk.text) continue;
      if (blk.tag === "h1" && blk.text === data.title) continue;
      let el;
      if (blk.tag === "table") el = buildTableEl(blk.text);
      else if (blk.tag === "pre") {
        el = document.createElement("div"); el.className = "code-box";
        const head = document.createElement("div"); head.className = "code-head";
        const lang = document.createElement("span"); lang.textContent = blk.code_language || "code";
        head.appendChild(lang);
        head.appendChild(makeCopyCodeBtn(blk.text || "", btnFactory));
        const pre = document.createElement("pre");
        const code = document.createElement("code"); code.textContent = blk.text;
        pre.appendChild(code); el.appendChild(head); el.appendChild(pre);
      } else if (blk.tag === "blockquote") { el = document.createElement("blockquote"); appendInline(el, blk.text); }
      else if (/^h[1-6]$/.test(blk.tag)) { el = document.createElement(blk.tag); appendInline(el, blk.text); }
      else if (blk.tag === "li") { el = document.createElement("li"); appendInline(el, blk.text); }
      else { el = document.createElement("p"); appendInline(el, blk.text); }
      if (typeof focusLiveBlock === "function" && blk.block_index !== undefined) {
        el.className = (el.className ? el.className + " " : "") + "blk-hit";
        el.addEventListener("click", () => focusLiveBlock(blk.block_index));
      }
      card.appendChild(el);
    }

    const imgs = ((data && data.images) || []).slice(0, 12);
    if (imgs.length) {
      const grid = document.createElement("div"); grid.className = "imgs";
      for (const im of imgs) {
        if (!im.url || !isSafeHttpUrl(im.url)) continue;
        const imgEl = document.createElement("img");
        imgEl.loading = "lazy"; imgEl.referrerPolicy = "no-referrer";
        imgEl.src = im.url; imgEl.alt = im.alt || "";
        grid.appendChild(imgEl);
      }
      if (grid.children.length > 0) card.appendChild(grid);
    }
  }

  function renderKpiBar(data) {
    const wb = (data && data.model_weight_bytes) || {};
    const artKb = Number(wb.article || 0) > 0 ? (Number(wb.article) / 1024).toFixed(2) + " KiB" : "22.68 KiB";
    const ts = (data && data.token_stats) || {};
    const pct = (Number(ts.token_savings_ratio || 0) * 100).toFixed(1);
    const kpi = document.createElement("div");
    kpi.className = "kpi";
    const addChip = (label, val, tone) => {
      const chip = document.createElement("span");
      chip.className = "kpi-chip" + (tone ? " " + tone : "");
      chip.appendChild(document.createTextNode(label + " "));
      const st = document.createElement("strong");
      st.textContent = val;
      chip.appendChild(st);
      kpi.appendChild(chip);
    };
    addChip("WASM 推理", Number((data && data.engine_latency_ms) || 0).toFixed(2) + " ms", "");
    addChip("Token 瘦身", "-" + pct + "%", "rose");
    addChip("微模型", artKb + " INT8", "violet");
    return kpi;
  }

  function renderTraceTab(body, trace, onSelect) {
    for (const tr of trace) {
      const item = document.createElement("div");
      item.className = "trace-item" + (tr.kept ? " kept" : "");
      const meta = document.createElement("div"); meta.className = "trace-meta";
      const badge = document.createElement("span");
      badge.className = "badge " + (tr.kept ? "kept" : "pruned");
      badge.textContent =
        (tr.kept ? "KEPT" : "PRUNED") + " · " + (tr.predicted_role || "block") +
        " (" + Math.round(Number(tr.confidence || 0) * 100) + "%)";
      const pspan = document.createElement("span");
      pspan.textContent = "#" + tr.block_index + " " + (tr.dom_path || tr.tag || "");
      meta.appendChild(badge); meta.appendChild(pspan);
      const prev = document.createElement("div"); prev.textContent = tr.preview_text || "";
      item.appendChild(meta); item.appendChild(prev);
      item.addEventListener("click", () => onSelect(tr.block_index));
      body.appendChild(item);
    }
  }

  function renderPagerBar(card, data, livePager, onLinkClick, onBtnClick) {
    const nav = (data && data.navigation) || {};
    const pagerEntries = [
      ["← 上一页 / 上一章", isSafeHttpUrl(nav.prev_url) ? nav.prev_url : "", livePager && livePager.prev],
      ["目录", isSafeHttpUrl(nav.toc_url) ? nav.toc_url : "", livePager && livePager.toc],
      ["下一页 / 下一章 →", isSafeHttpUrl(nav.next_url) ? nav.next_url : "", livePager && livePager.next],
    ].filter(([, href, liveEl]) => Boolean(href || liveEl));
    if (!pagerEntries.length) return;
    const pager = document.createElement("div"); pager.className = "pager";
    for (const [lbl, href, liveEl] of pagerEntries) {
      if (href) {
        const a = document.createElement("a"); a.href = href; a.textContent = lbl;
        a.addEventListener("click", onLinkClick);
        pager.appendChild(a);
      } else if (liveEl) {
        const b = document.createElement("button"); b.type = "button"; b.textContent = lbl;
        b.addEventListener("click", () => onBtnClick(liveEl));
        pager.appendChild(b);
      }
    }
    card.appendChild(pager);
  }

  function findLivePaginationControls(rootId) {
    const out = { prev: null, toc: null, next: null };
    if (typeof document.querySelectorAll !== "function") return out;
    const prevRe = /^(上一章|上一页|上一话|上一节|上一篇|prev(ious)?(\s+page|\s+chapter)?|«\s*prev)$/i;
    const nextRe = /^(下一章|下一页|下一话|下一节|下一篇|next(\s+page|\s+chapter)?|next\s*»)$/i;
    const tocRe = /^(目录|章节目录|章节列表|返回目录|全部章节|table of contents|contents|toc)$/i;
    const prevSubRe = /(上一章|上一页|上一话|上一节|上一篇|\bprevious\b|\bprev\b)/i;
    const nextSubRe = /(下一章|下一页|下一话|下一节|下一篇|\bnext\b)/i;
    const tocSubRe = /(返回目录|章节目录|章节列表|全部章节|table of contents)/i;
    const nodes = Array.from(document.querySelectorAll("a,button,[role='button']")).filter(
      (el) => !el.closest("#" + rootId)
    );
    const score = (el, exactRe, subRe, relToken) => {
      const rel = String((el.getAttribute && el.getAttribute("rel")) || "").toLowerCase();
      if (relToken && rel.split(/\s+/).includes(relToken)) return 3;
      const txt = String(el.innerText !== undefined ? el.innerText : el.textContent || "").replace(/\s+/g, " ").trim();
      if (!txt || txt.length > 36) return 0;
      return exactRe.test(txt) ? 2 : (subRe.test(txt) ? 1 : 0);
    };
    let bestP = 0, bestT = 0, bestN = 0;
    for (const el of nodes) {
      const ps = score(el, prevRe, prevSubRe, "prev");
      if (ps > bestP) { bestP = ps; out.prev = el; }
      const ns = score(el, nextRe, nextSubRe, "next");
      if (ns > bestN) { bestN = ns; out.next = el; }
      const ts = score(el, tocRe, tocSubRe, "contents");
      if (ts > bestT) { bestT = ts; out.toc = el; }
    }
    return out;
  }

  window.__SENTINEL_RENDER__ = {
    SHADOW_STYLES,
    isSafeHttpUrl,
    appendInline,
    splitGfmRow,
    buildTableEl,
    normalizeTableGfmText,
    normalizeTableElementText,
    renderSanitizedCleanHtml,
    renderReaderBody,
    renderKpiBar,
    renderTraceTab,
    renderPagerBar,
    findLivePaginationControls,
  };
})();
