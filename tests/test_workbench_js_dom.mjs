export function makeMiniNode(tagName, textContent = "") {
  const attrs = new Map();
  const children = [];
  let ownText = textContent;
  const listeners = new Map();
  const clsSet = new Set();

  const node = {
    nodeType: 1,
    tagName: String(tagName || "DIV").toUpperCase(),
    parentNode: null,
    children,
    childNodes: children,
    style: {},
    id: "",
    get className() {
      return Array.from(clsSet).join(" ");
    },
    set className(val) {
      clsSet.clear();
      for (const tok of String(val || "").split(/\s+/).filter(Boolean)) clsSet.add(tok);
    },
    classList: {
      add(c) { clsSet.add(String(c)); },
      remove(c) { clsSet.delete(String(c)); },
      toggle(c) { if (clsSet.has(c)) clsSet.delete(c); else clsSet.add(c); },
      contains(c) { return clsSet.has(String(c)); },
    },
    get textContent() {
      const childText = children
        .map((c) => (c.nodeType === 3 ? (c.nodeValue || c.textContent || "") : c.textContent))
        .join("");
      return ownText + childText;
    },
    set textContent(v) {
      children.length = 0;
      ownText = String(v === undefined || v === null ? "" : v);
      node.innerText = ownText;
    },
    innerText: textContent,
    setAttribute(k, v) {
      const key = String(k);
      const val = String(v);
      attrs.set(key, val);
      if (key === "id") node.id = val;
      if (key === "class") node.className = val;
    },
    getAttribute(k) {
      return attrs.has(String(k)) ? attrs.get(String(k)) : null;
    },
    hasAttribute(k) {
      return attrs.has(String(k));
    },
    getAttributeNames() {
      return Array.from(attrs.keys());
    },
    removeAttribute(k) {
      attrs.delete(String(k));
    },
    appendChild(ch) {
      if (ch && typeof ch === "object") ch.parentNode = node;
      children.push(ch);
      return ch;
    },
    remove() {},
    addEventListener(ev, fn) {
      if (!listeners.has(ev)) listeners.set(ev, []);
      listeners.get(ev).push(fn);
    },
    _trigger(ev, evObj) {
      const payload = evObj || { target: node, stopPropagation() {}, preventDefault() {} };
      const out = [];
      for (const fn of listeners.get(ev) || []) out.push(fn(payload));
      return Promise.all(out);
    },
    _click(targetOverride) {
      const target = targetOverride || node;
      let stopped = false;
      const ev = {
        target,
        stopPropagation() { stopped = true; },
        preventDefault() {},
      };
      let cur = target;
      while (cur && !stopped) {
        if (typeof cur._dispatchLocal === "function") cur._dispatchLocal("click", ev);
        cur = cur.parentNode;
      }
    },
    _dispatchLocal(evName, evObj) {
      for (const fn of listeners.get(evName) || []) fn(evObj);
    },
    closest(sel) {
      const parts = String(sel || "").split(",").map((s) => s.trim().toLowerCase()).filter(Boolean);
      let cur = node;
      while (cur && cur.nodeType === 1) {
        for (const p of parts) {
          if (p.startsWith("#")) {
            if (cur.id === p.slice(1)) return cur;
          } else if (p === "a[href]") {
            if (cur.tagName === "A" && (cur.hasAttribute("href") || cur.href)) return cur;
          } else if (cur.tagName.toLowerCase() === p) {
            return cur;
          }
        }
        cur = cur.parentNode;
      }
      return null;
    },
    attachShadow() {
      const shadow = makeMiniNode("#shadow");
      node.shadowRoot = shadow;
      return shadow;
    },
    querySelectorAll(sel) {
      const tags = new Set(sel.split(",").map((s) => s.trim().toUpperCase()));
      const out = [];
      const walk = (n) => {
        for (const c of n.children || []) {
          if (c.nodeType === 1) {
            if (tags.has(c.tagName)) out.push(c);
            walk(c);
          }
        }
      };
      walk(node);
      return out;
    },
    cloneNode() {
      return {
        outerHTML: "<html><body></body></html>",
        querySelector() { return null; },
        querySelectorAll() { return []; },
      };
    },
  };
  return node;
}

export function makeTextNode(t) {
  const s = String(t === undefined || t === null ? "" : t);
  return { nodeType: 3, tagName: "#TEXT", nodeValue: s, textContent: s, parentNode: null };
}

function decodeEntities(s) {
  return String(s || "")
    .replace(/&lt;/g, "<")
    .replace(/&gt;/g, ">")
    .replace(/&quot;/g, '"')
    .replace(/&#39;/g, "'")
    .replace(/&amp;/g, "&");
}

export function createMiniDomParser() {
  const VOID_TAGS = new Set(["img", "br", "hr", "meta", "link", "input", "base", "source"]);
  const RAW_TAGS = new Set(["script", "style"]);

  return class MiniDOMParser {
    parseFromString(html) {
      const src = String(html || "");
      const body = makeMiniNode("body");
      const stack = [body];
      let i = 0;

      while (i < src.length) {
        const lt = src.indexOf("<", i);
        if (lt === -1) {
          if (i < src.length) stack[stack.length - 1].appendChild(makeTextNode(decodeEntities(src.slice(i))));
          break;
        }
        if (lt > i) {
          stack[stack.length - 1].appendChild(makeTextNode(decodeEntities(src.slice(i, lt))));
        }
        if (src.startsWith("<!--", lt)) {
          const endC = src.indexOf("-->", lt + 4);
          i = endC === -1 ? src.length : endC + 3;
          continue;
        }
        let gt = -1;
        let quote = "";
        for (let j = lt + 1; j < src.length; j++) {
          const ch = src[j];
          if (quote) {
            if (ch === quote) quote = "";
          } else if (ch === '"' || ch === "'") {
            quote = ch;
          } else if (ch === ">") {
            gt = j;
            break;
          }
        }
        if (gt === -1) break;
        const inner = src.slice(lt + 1, gt).trim();
        i = gt + 1;
        if (!inner || inner.startsWith("!")) continue;

        if (inner.startsWith("/")) {
          const closeName = inner.slice(1).trim().toLowerCase();
          for (let k = stack.length - 1; k >= 1; k--) {
            if (stack[k].tagName.toLowerCase() === closeName) {
              stack.length = k;
              break;
            }
          }
          continue;
        }

        const selfClosing = inner.endsWith("/");
        const bodyStr = selfClosing ? inner.slice(0, -1).trim() : inner;
        const nameMatch = bodyStr.match(/^([a-zA-Z0-9:-]+)/);
        if (!nameMatch) continue;
        const tag = nameMatch[1].toLowerCase();
        const el = makeMiniNode(tag);
        const attrStr = bodyStr.slice(nameMatch[0].length);
        const attrRe = /([a-zA-Z0-9_:-]+)(?:\s*=\s*(?:"([^"]*)"|'([^']*)'|([^\s"'>/]+)))?/g;
        let am;
        while ((am = attrRe.exec(attrStr)) !== null) {
          const val = am[2] !== undefined ? am[2] : (am[3] !== undefined ? am[3] : (am[4] !== undefined ? am[4] : ""));
          el.setAttribute(am[1].toLowerCase(), decodeEntities(val));
        }
        stack[stack.length - 1].appendChild(el);

        if (RAW_TAGS.has(tag) && !selfClosing) {
          const closeTag = "</" + tag + ">";
          const lowerRest = src.slice(i).toLowerCase();
          const closeIdx = lowerRest.indexOf(closeTag);
          if (closeIdx === -1) {
            el.appendChild(makeTextNode(src.slice(i)));
            i = src.length;
          } else {
            el.appendChild(makeTextNode(src.slice(i, i + closeIdx)));
            i = i + closeIdx + closeTag.length;
          }
          continue;
        }

        if (!selfClosing && !VOID_TAGS.has(tag)) {
          stack.push(el);
        }
      }

      return { body };
    }
  };
}

export function createMockBrowserDoc(allLive, { imgs = [], pagerControls = [] } = {}) {
  const docEl = makeMiniNode("html");
  const headEl = makeMiniNode("head");
  const bodyEl = makeMiniNode("body");
  const removeFrom = (parent, node) => {
    const idx = parent.children.indexOf(node);
    if (idx !== -1) parent.children.splice(idx, 1);
  };
  const createElement = (tag) => {
    const el = makeMiniNode(tag);
    el.remove = () => { removeFrom(docEl, el); removeFrom(headEl, el); };
    return el;
  };
  const document = {
    documentElement: docEl,
    head: headEl,
    body: bodyEl,
    getElementById(id) {
      return docEl.children.find((c) => c.id === id) || headEl.children.find((c) => c.id === id) || null;
    },
    createElement,
    createTextNode: makeTextNode,
    querySelectorAll(sel) {
      if (sel === "img") return imgs;
      if (sel.includes("a,button")) return pagerControls;
      if (sel.includes("data-sentinel-live-status") || sel.includes("data-sentinel-live-focus")) {
        return allLive.filter(
          (el) => el.getAttribute("data-sentinel-live-status") !== null || el.getAttribute("data-sentinel-live-focus") !== null
        );
      }
      return allLive;
    },
  };
  return { docEl, headEl, bodyEl, document };
}
