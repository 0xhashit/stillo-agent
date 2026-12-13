// A small Markdown renderer for model output. Every piece of text is escaped; the only HTML it makes is its own
// fixed set of tags. Links keep only http, https and mailto addresses and open in the person's browser.
"use strict";

const Markdown = (() => {
  const esc = (s) => s.replace(/&/g, "&amp;").replace(/</g, "&lt;").replace(/>/g, "&gt;")
                      .replace(/"/g, "&quot;").replace(/'/g, "&#39;");

  function safeUrl(url) {
    const u = url.trim();
    return /^(https?:\/\/|mailto:)/i.test(u) ? u : null;
  }

  // Inline: code spans first (their content stays literal), then links, emphasis and autolinks.
  function inline(src) {
    const slots = [];
    const keep = (html) => "\u0000" + (slots.push(html) - 1) + "\u0000";
    let s = src.replace(/(`+)([\s\S]*?[^`])\1(?!`)/g, (_, ticks, code) => keep("<code>" + esc(code.trim() ? code.replace(/^ (.*) $/, "$1") : code) + "</code>"));
    s = s.replace(/\[([^\]\n]+)\]\(\s*<?([^)\s>]+)>?(?:\s+"[^"]*")?\s*\)/g, (m, text, url) => {
      const u = safeUrl(url);
      if (!u) return m;
      return keep('<a href="' + esc(u) + '" title="' + esc(u) + '">' + inlineText(text) + "</a>");
    });
    s = s.replace(/<(https?:\/\/[^\s>]+)>/g, (_, u) => keep('<a href="' + esc(u) + '">' + esc(u) + "</a>"));
    s = s.replace(/(^|[\s(])(https?:\/\/[^\s<>()]+[^\s<>().,;:!?'"])/g, (_, pre, u) => pre + keep('<a href="' + esc(u) + '">' + esc(u) + "</a>"));
    s = inlineText(s);
    return s.replace(/\u0000(\d+)\u0000/g, (_, i) => slots[+i]);
  }

  function inlineText(s) {
    s = esc(s).replace(/&#39;/g, "'");
    s = s.replace(/\*\*\*([^*\n]+)\*\*\*/g, "<strong><em>$1</em></strong>");
    s = s.replace(/\*\*([^*\n](?:[^\n]*?[^*\n])?)\*\*/g, "<strong>$1</strong>");
    s = s.replace(/__([^_\n]+)__/g, "<strong>$1</strong>");
    s = s.replace(/(^|[^*\w])\*([^*\s](?:[^*\n]*?[^*\s])?)\*(?!\*)/g, "$1<em>$2</em>");
    s = s.replace(/(^|[^_\w])_([^_\s](?:[^_\n]*?[^_\s])?)_(?![_\w])/g, "$1<em>$2</em>");
    s = s.replace(/~~([^~\n]+)~~/g, "<del>$1</del>");
    s = s.replace(/ {2,}\n/g, "<br>");
    return s;
  }

  const fenceRe = /^ {0,3}(`{3,}|~{3,})\s*([\w+#.-]*)[^\n]*$/;
  const listRe = /^( *)([-*+]|\d{1,9}[.)])\s+(.*)$/;
  const isTableSep = (l) => /^\s*\|?\s*:?-{2,}:?\s*(\|\s*:?-{2,}:?\s*)*\|?\s*$/.test(l) && l.includes("-");
  const cells = (l) => l.trim().replace(/^\|/, "").replace(/\|$/, "").split(/(?<!\\)\|/).map((c) => c.trim().replace(/\\\|/g, "|"));

  function blocks(lines) {
    const out = [];
    let i = 0;
    let para = [];
    const flush = () => {
      if (para.length) out.push("<p>" + inline(para.join("\n")) + "</p>");
      para = [];
    };
    while (i < lines.length) {
      const line = lines[i];
      let m;
      if (!line.trim()) { flush(); i++; continue; }
      if ((m = line.match(fenceRe))) {
        flush();
        const fence = m[1];
        const lang = m[2] || "";
        const body = [];
        i++;
        while (i < lines.length && !lines[i].trim().startsWith(fence)) body.push(lines[i++]);
        i++; // the closing fence (or the end while still streaming)
        out.push(codeBlock(body.join("\n"), lang, i > lines.length));
        continue;
      }
      if ((m = line.match(/^ {0,3}(#{1,6})\s+(.*?)\s*#*\s*$/))) {
        flush();
        const n = m[1].length;
        out.push("<h" + n + ">" + inline(m[2]) + "</h" + n + ">");
        i++;
        continue;
      }
      if (/^ {0,3}([-*_])(\s*\1){2,}\s*$/.test(line)) { flush(); out.push("<hr>"); i++; continue; }
      if (/^ {0,3}>/.test(line)) {
        flush();
        const body = [];
        while (i < lines.length && /^ {0,3}>/.test(lines[i])) body.push(lines[i++].replace(/^ {0,3}> ?/, ""));
        out.push("<blockquote>" + blocks(body) + "</blockquote>");
        continue;
      }
      if (line.includes("|") && i + 1 < lines.length && isTableSep(lines[i + 1])) {
        flush();
        const head = cells(line);
        const aligns = cells(lines[i + 1]).map((c) => (c.startsWith(":") && c.endsWith(":") ? "center" : c.endsWith(":") ? "right" : ""));
        i += 2;
        const rows = [];
        while (i < lines.length && lines[i].includes("|") && lines[i].trim()) rows.push(cells(lines[i++]));
        const cell = (tag, c, k) => "<" + tag + (aligns[k] ? ' class="a-' + aligns[k] + '"' : "") + ">" + inline(c || "") + "</" + tag + ">";
        out.push('<div class="table"><table><thead><tr>' + head.map((c, k) => cell("th", c, k)).join("") +
                 "</tr></thead><tbody>" + rows.map((r) => "<tr>" + head.map((_, k) => cell("td", r[k], k)).join("") + "</tr>").join("") +
                 "</tbody></table></div>");
        continue;
      }
      if ((m = line.match(listRe)) && (para.length === 0 || m[1].length === 0)) {
        flush();
        i = list(lines, i, out);
        continue;
      }
      para.push(line);
      i++;
    }
    flush();
    return out.join("");
  }

  function list(lines, i, out) {
    const first = lines[i].match(listRe);
    const indent = first[1].length;
    const ordered = /\d/.test(first[2]);
    const start = ordered ? parseInt(first[2], 10) : 1;
    const items = [];
    let tight = true;
    while (i < lines.length) {
      const m = lines[i].match(listRe);
      if (m && m[1].length === indent && /\d/.test(m[2]) === ordered) {
        const item = [m[3]];
        i++;
        while (i < lines.length) {
          const l = lines[i];
          const sub = l.match(listRe);
          if (sub && sub[1].length <= indent) break;
          if (!l.trim()) {
            const next = lines[i + 1];
            if (next !== undefined && next.match(/^\s+/) && next.match(/^\s+/)[0].length > indent) { tight = false; item.push(""); i++; continue; }
            break;
          }
          if (!sub && !/^\s/.test(l)) {
            if (item.length && item[item.length - 1].trim()) { item.push(l); i++; continue; } // lazy continuation
            break;
          }
          item.push(l.replace(new RegExp("^ {0," + (indent + 4) + "}"), ""));
          i++;
        }
        items.push(item);
        if (i < lines.length && !lines[i].trim()) {
          const next = lines[i + 1];
          const nm = next && next.match(listRe);
          if (nm && nm[1].length === indent && /\d/.test(nm[2]) === ordered) { tight = false; i++; continue; }
        }
        continue;
      }
      break;
    }
    const tag = ordered ? "ol" : "ul";
    const html = items.map((item) => {
      let text = item.join("\n");
      let check = "";
      const t = text.match(/^\[([ xX])\]\s+/);
      if (t) {
        check = '<span class="check' + (t[1] === " " ? "" : " done") + '"></span>';
        text = text.slice(t[0].length);
      }
      const inner = blocks(text.split("\n"));
      const body = tight ? inner.replace(/^<p>([\s\S]*?)<\/p>/, "$1") : inner;
      return "<li" + (check ? ' class="task"' : "") + ">" + check + body + "</li>";
    }).join("");
    out.push("<" + tag + (ordered && start !== 1 ? ' start="' + start + '"' : "") + ">" + html + "</" + tag + ">");
    return i;
  }

  function codeBlock(code, lang, open) {
    return '<div class="code' + (open ? " open" : "") + '"><div class="code-head"><span>' + esc(lang || "text") +
           '</span><button class="copy" data-copy>Copy</button></div><pre><code>' + highlight(code, lang) + "</code></pre></div>";
  }

  // Light highlighting: comments, strings and numbers in common languages. Applied to escaped text.
  function highlight(code, lang) {
    const l = (lang || "").toLowerCase();
    const e = esc(code);
    if (!l || l === "text" || l === "txt" || l === "markdown" || l === "md") return e;
    const hash = /^(sh|bash|zsh|shell|console|python|py|ruby|rb|yaml|yml|toml|ini|conf|perl|r|make|makefile|dockerfile)$/.test(l);
    const slash = /^(c|h|cpp|c\+\+|cc|hpp|js|javascript|ts|typescript|tsx|jsx|java|go|rust|rs|swift|kotlin|kt|cs|csharp|php|scss|css|json|jsonc|zig|dart|scala|glsl|meson)$/.test(l);
    const parts = [];
    if (slash) parts.push("\\/\\/[^\\n]*", "\\/\\*[\\s\\S]*?\\*\\/");
    if (hash) parts.push("#[^\\n]*");
    if (l === "sql" || l === "lua" || l === "haskell") parts.push("--[^\\n]*");
    parts.push("&quot;(?:[^&\\n]|&(?!quot;))*?&quot;", "&#39;(?:[^&\\n]|&(?!#39;))*?&#39;", "`[^`\\n]*`");
    parts.push("\\b\\d+(?:\\.\\d+)?\\b");
    const re = new RegExp(parts.join("|"), "g");
    return e.replace(re, (m) => {
      const cls = /^(\/\/|\/\*|#|--)/.test(m) ? "c" : /^\d/.test(m) ? "n" : "s";
      return '<span class="tok-' + cls + '">' + m + "</span>";
    });
  }

  function render(src) {
    if (!src) return "";
    return blocks(String(src).replace(/\r\n?/g, "\n").split("\n"));
  }

  return { render, esc, safeUrl };
})();
