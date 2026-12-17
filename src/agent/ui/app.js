// Stillo Agent overlay. Talks to the C side through window.webkit.messageHandlers.agent (out) and
// window.agentReceive (in). All model and tool text goes through Markdown.render or textContent, never raw HTML.
"use strict";

const $ = (id) => document.getElementById(id);
const el = (tag, cls, text) => {
  const e = document.createElement(tag);
  if (cls) e.className = cls;
  if (text !== undefined && text !== null) e.textContent = text;
  return e;
};

function post(msg) {
  const h = window.webkit && window.webkit.messageHandlers && window.webkit.messageHandlers.agent;
  if (h) h.postMessage(msg);
  else console.log("→", msg);
}

/* ------------------------------------------------------------------ icons */

const ICONS = {
  compose: '<path d="M4 20h4L19 9l-4-4L4 16v4Z"/><path d="m14 6 4 4"/>',
  search: '<circle cx="11" cy="11" r="6.5"/><path d="m16 16 4.5 4.5"/>',
  plus: '<path d="M12 5v14M5 12h14"/>',
  gear: '<circle cx="12" cy="12" r="3"/><path d="M12 2.5v3M12 18.5v3M4.2 4.2l2.1 2.1M17.7 17.7l2.1 2.1M2.5 12h3M18.5 12h3M4.2 19.8l2.1-2.1M17.7 6.3l2.1-2.1"/>',
  sidebar: '<rect x="3" y="4.5" width="18" height="15" rx="3"/><path d="M9 4.5v15"/>',
  display: '<rect x="3" y="4" width="18" height="12.5" rx="2.5"/><path d="M9 20.5h6M12 16.5v4"/>',
  close: '<path d="m6 6 12 12M18 6 6 18"/>',
  spark: '<path d="M12 3c.6 4.6 3.4 7.4 8 8-4.6.6-7.4 3.4-8 8-.6-4.6-3.4-7.4-8-8 4.6-.6 7.4-3.4 8-8Z"/>',
  external: '<path d="M14 4h6v6M20 4l-9 9"/><path d="M18 14v4.5A1.5 1.5 0 0 1 16.5 20h-11A1.5 1.5 0 0 1 4 18.5v-11A1.5 1.5 0 0 1 5.5 6H10"/>',
  screen: '<path d="M4 8V5.5A1.5 1.5 0 0 1 5.5 4H8M16 4h2.5A1.5 1.5 0 0 1 20 5.5V8M20 16v2.5a1.5 1.5 0 0 1-1.5 1.5H16M8 20H5.5A1.5 1.5 0 0 1 4 18.5V16"/><circle cx="12" cy="12" r="3"/>',
  mic: '<rect x="9" y="3" width="6" height="11" rx="3"/><path d="M5.5 11a6.5 6.5 0 0 0 13 0M12 17.5V21"/>',
  up: '<path d="M12 19V5M6 11l6-6 6 6"/>',
  stop: '<rect x="6" y="6" width="12" height="12" rx="2.5" fill="black"/>',
  folder: '<path d="M3.5 7A1.5 1.5 0 0 1 5 5.5h4l2 2.5h8A1.5 1.5 0 0 1 20.5 9.5V17a1.5 1.5 0 0 1-1.5 1.5H5A1.5 1.5 0 0 1 3.5 17V7Z"/>',
  chev: '<path d="m9 5 7 7-7 7"/>',
  check: '<path d="m5 12.5 4.5 4.5L19 7.5"/>',
  alert: '<path d="M12 3.5 2.5 20h19L12 3.5Z"/><path d="M12 10v4.5M12 17.2v.3"/>',
  retry: '<path d="M4 12a8 8 0 0 1 14-5.3L20 9"/><path d="M20 4v5h-5"/><path d="M20 12a8 8 0 0 1-14 5.3L4 15"/><path d="M4 20v-5h5"/>',
  pencil: '<path d="M4 20h4L19 9l-4-4L4 16v4Z"/><path d="M13.5 6.5l4 4"/>',
  down: '<path d="M12 5v14M6 13l6 6 6-6"/>',
  copy: '<rect x="8" y="8" width="12" height="12" rx="2.5"/><path d="M16 8V5.5A1.5 1.5 0 0 0 14.5 4h-9A1.5 1.5 0 0 0 4 5.5v9A1.5 1.5 0 0 0 5.5 16H8"/>',
  more: '<circle cx="6" cy="12" r="1.3" fill="black"/><circle cx="12" cy="12" r="1.3" fill="black"/><circle cx="18" cy="12" r="1.3" fill="black"/>',
  terminal: '<rect x="3" y="4.5" width="18" height="15" rx="2.5"/><path d="m7 9.5 3 2.5-3 2.5M12.5 15H17"/>',
  globe: '<circle cx="12" cy="12" r="8.5"/><path d="M3.5 12h17M12 3.5c2.5 2.6 3.5 5.4 3.5 8.5s-1 5.9-3.5 8.5c-2.5-2.6-3.5-5.4-3.5-8.5s1-5.9 3.5-8.5Z"/>',
  eye: '<path d="M2.5 12S6 5.5 12 5.5 21.5 12 21.5 12 18 18.5 12 18.5 2.5 12 2.5 12Z"/><circle cx="12" cy="12" r="2.8"/>',
  cursor: '<path d="m5 4 13 6.5-5.5 1.8L10.7 18 5 4Z"/>',
  people: '<circle cx="9" cy="8.5" r="3"/><path d="M3.5 19c.5-3 2.7-5 5.5-5s5 2 5.5 5"/><circle cx="17" cy="9.5" r="2.3"/><path d="M16 14.2c2.4 0 4 1.6 4.5 4"/>',
  brain: '<path d="M9 4.5a3 3 0 0 0-3 3 3 3 0 0 0-2 5 3 3 0 0 0 2 5 3 3 0 0 0 3 2.5V4.5ZM15 4.5a3 3 0 0 1 3 3 3 3 0 0 1 2 5 3 3 0 0 1-2 5 3 3 0 0 1-3 2.5V4.5Z"/>',
  keyboard: '<rect x="2.5" y="6" width="19" height="12" rx="2.5"/><path d="M6 10h.5M9.5 10h.5M13.5 10h.5M17.5 10h.5M7 14h10"/>',
  shield: '<path d="M12 3 4.5 6v5.5c0 4.6 3.1 8 7.5 9.5 4.4-1.5 7.5-4.9 7.5-9.5V6L12 3Z"/>',
  tool: '<path d="M14.5 5.5a4 4 0 0 0 4.9 5L20 11l-9 9-3.5-3.5 9-9-.5-.6a4 4 0 0 0-1.5-1.4Z"/>',
  quote: '<path d="M5 17.5c2.5-.6 4-2.6 4-5.5V7H5v5h3M14 17.5c2.5-.6 4-2.6 4-5.5V7h-4v5h3"/>',
  bulb: '<path d="M9 18h6M10 21h4M12 3a6 6 0 0 0-3.6 10.8c.7.6 1.1 1.4 1.1 2.2h5c0-.8.4-1.6 1.1-2.2A6 6 0 0 0 12 3Z"/>',
  translate: '<path d="M3.5 5.5h9M8 3.5v2M5.5 5.5c.5 3 2.5 5.5 5.5 7M10.5 5.5c-.5 3-2.5 6-6 8"/><path d="m12 20.5 4-9.5 4 9.5M13.3 17.5h5.4"/>',
  list: '<path d="M9 6.5h11M9 12h11M9 17.5h11"/><circle cx="4.8" cy="6.5" r="1" fill="black"/><circle cx="4.8" cy="12" r="1" fill="black"/><circle cx="4.8" cy="17.5" r="1" fill="black"/>',
  image: '<rect x="3.5" y="4.5" width="17" height="15" rx="2.5"/><circle cx="9" cy="10" r="1.8"/><path d="m4 17.5 5-4.5 4 3.5 3-2.5 4.5 3.5"/>',
  expand: '<path d="M14 4h6v6M10 20H4v-6M20 4l-6.5 6.5M4 20l6.5-6.5"/>',
  save: '<path d="M12 4v11M7.5 10.5 12 15l4.5-4.5M5 19.5h14"/>',
};

/* The window controls of the popped-out window: Adwaita's own glyphs (16 px, filled), as on every Stillo window. */
const WINDOW_ICONS = {
  "win-minimize": '<path d="M4 10h8v2H4z"/>',
  "win-maximize": '<path d="M4 4v8h8V4zm2 2h4v4H6z"/>',
  "win-restore": '<path d="M5 5v6h6V5zm2 2h2v2H7z"/>',
  "win-close": '<path d="M4 4h1.03c.25.01.51.13.69.31L8 6.59l2.31-2.28c.27-.23.45-.3.69-.31h1v1c0 .29-.04.55-.25.75L9.47 8.03l2.25 2.25c.19.19.28.45.28.72v1h-1c-.27 0-.53-.09-.72-.28L8 9.44l-2.28 2.28c-.19.19-.45.28-.72.28H4v-1c0-.27.09-.53.28-.72l2.28-2.25-2.28-2.28C4.07 5.55 3.98 5.28 4 5z"/>',
};

function iconUrl(name) {
  if (WINDOW_ICONS[name]) {
    const svg = '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 16 16" fill="black">' + WINDOW_ICONS[name] + "</svg>";
    return 'url("data:image/svg+xml;utf8,' + encodeURIComponent(svg) + '")';
  }
  const body = ICONS[name] || ICONS.tool;
  const svg = '<svg xmlns="http://www.w3.org/2000/svg" viewBox="0 0 24 24" fill="none" stroke="black" stroke-width="1.8" ' +
              'stroke-linecap="round" stroke-linejoin="round">' + body + "</svg>";
  return 'url("data:image/svg+xml;utf8,' + encodeURIComponent(svg) + '")';
}
function icon(name, cls) {
  const s = el("span", "icon" + (cls ? " " + cls : ""));
  s.style.setProperty("--icon", iconUrl(name));
  return s;
}
function hydrateIcons(root) {
  for (const s of root.querySelectorAll(".icon[data-icon]")) s.style.setProperty("--icon", iconUrl(s.dataset.icon));
}

/* ------------------------------------------------------------------ state */

const S = {
  providers: { providers: [] },
  status: {},
  index: { conversations: [], projects: [] },
  conv: null,             // the open conversation, with messages and subagents
  draftProject: null,     // project for a new chat
  busy: {},               // conversation id -> bool
  live: null,             // {thinking, text, tools: [{id, name}]} for the open conversation's main run
  subLive: {},            // sub-agent run id -> live text
  results: {},            // tool_use_id -> tool_result block (live, before the user message lands)
  output: {},             // tool_use_id -> streamed command output
  approvals: {},          // approval id -> event
  open: new Set(),        // step ids the person expanded
  expanded: new Set(),    // sub-agent cards the person expanded
  collapsed: new Set(JSON.parse(localStorage.getItem("collapsedProjects") || "[]")),
  attachments: [],
  search: null,           // null, or a Set of matching conversation ids
  vmOpen: false,
  vm: { state: "stopped" },
  voiceOn: false,
  editingProject: null,
  mini: false,            // the compact bar
  sel: null,              // the selection offered with Explain, Rewrite, Translate and Summarize
  quick: null,            // {action, text, answer, done, error}: a quick answer
  away: [],               // chats that finished while the agent was hidden
  imageMode: false,       // the next message asks for a picture
};

/* ------------------------------------------------------------------ helpers */

function convMeta(id) { return S.index.conversations.find((c) => c.id === id); }
function project(id) { return S.index.projects.find((p) => p.id === id); }
function nearBottom() { const s = $("scroller"); return s.scrollHeight - s.scrollTop - s.clientHeight < 120; }
function toBottom() { const s = $("scroller"); s.scrollTop = s.scrollHeight; }
function toast(text) {
  const t = el("div", "toast", text);
  $("toasts").append(t);
  setTimeout(() => t.remove(), 4200);
}
function relTime(sec) {
  if (!sec) return "";
  const d = Date.now() / 1000 - sec;
  if (d < 60) return "now";
  if (d < 3600) return Math.floor(d / 60) + " min";
  if (d < 86400) return Math.floor(d / 3600) + " h";
  return new Date(sec * 1000).toLocaleDateString(undefined, { month: "short", day: "numeric" });
}
function blocksOf(content) {
  if (typeof content === "string") return [{ type: "text", text: content }];
  return Array.isArray(content) ? content : [];
}
function textOf(content) {
  return blocksOf(content).filter((b) => b.type === "text").map((b) => b.text || "").join("\n");
}
function shortName(name) { return (name || "").replace(/^mcp__stillo__/, ""); }
function host(url) { try { return new URL(url).host || url; } catch { return url || ""; } }
function clip(s, n) { s = String(s || "").replace(/\s+/g, " ").trim(); return s.length > n ? s.slice(0, n - 1) + "…" : s; }

/* ------------------------------------------------------------------ theme and visibility */

function applyTheme(e) {
  document.documentElement.dataset.theme = e.dark ? "dark" : "light";
  document.body.classList.toggle("layer", !!e.layer);
  if (e.mode) setMode(e.mode);
  document.body.classList.toggle("reduce-motion", !!e.reduce_motion);
  if (e.font) document.documentElement.style.setProperty("--font", '"' + e.font.replace(/"/g, "") + '", "Inter", system-ui, sans-serif');
}

function setMode(mode) {
  S.mode = mode;
  document.body.classList.toggle("app", mode === "app");
  const app = mode === "app";
  $("open-window").hidden = app;
  /* The popped-out window gets Stillo's usual minimize, maximize and close on the right. */
  $("win-minimize").hidden = !app;
  $("win-maximize").hidden = !app;
  const close = $("close");
  close.className = app ? "titlebutton" : "icon-button";
  close.title = app ? "Close" : "Close (Esc)";
  const glyph = close.querySelector(".icon");
  glyph.dataset.icon = app ? "win-close" : "close";
  glyph.style.setProperty("--icon", iconUrl(glyph.dataset.icon));
}

function setMaximized(on) {
  const b = $("win-maximize"), glyph = b.querySelector(".icon");
  b.title = on ? "Restore" : "Maximize";
  glyph.dataset.icon = on ? "win-restore" : "win-maximize";
  glyph.style.setProperty("--icon", iconUrl(glyph.dataset.icon));
}

/* A quick question after a break starts fresh: the overlay opens on a new chat when the last one sat idle
 * for a quarter of an hour. The app window keeps its chat. */
const FRESH_AFTER_MS = 15 * 60 * 1000;

function shown(e) {
  e = e || {};
  if (e.mode) setMode(e.mode);
  if (e.style) S.style = e.style;
  if (e.translate_to) { S.translateTo = e.translate_to; $("translate-label").textContent = "Translate to " + e.translate_to; }
  if (e.images !== undefined) { S.imagesOn = !!e.images; $("image-mode").hidden = !S.imagesOn; if (!S.imagesOn) setImageMode(false); }
  const approvals = S.conv && Object.values(S.approvals).some((a) => a.conv === S.conv.id);
  const idleChat = S.conv && !S.busy[S.conv.id] && !approvals;
  if (S.mode !== "app" && S.hiddenAt && Date.now() - S.hiddenAt > FRESH_AFTER_MS && idleChat && !$("input").value.trim())
    newChat(null);
  S.hiddenAt = 0;
  /* Each opening offers the selection afresh (it arrives a moment later); an answer still streaming stays. */
  hideSelection();
  if (S.quick && S.quick.done) closeQuick();
  const working = S.conv && (S.busy[S.conv.id] || approvals || (S.conv.messages || []).length);
  setMini(S.mode !== "app" && (S.style || "compact") === "compact" && !working);
  if (e.away) renderAway(e.away);
  document.body.classList.add("shown");
  requestAnimationFrame(() => {
    if ($("sheet-layer").hidden) $("input").focus();
    sendPanelRect();
  });
}

/* As the overlay, only the panel takes clicks; a click beside it goes to the window there and closes the
 * overlay. While a sheet or menu covers everything, the whole surface takes clicks. */
let rectTimer = 0;
function sendPanelRect() {
  if (!document.body.classList.contains("layer")) return;
  clearTimeout(rectTimer);
  rectTimer = setTimeout(() => {
    if (!$("sheet-layer").hidden || !$("menu").hidden || $("lightbox")) { post({ type: "panel_rect", width: 0, height: 0 }); return; }
    const r = $("panel").getBoundingClientRect();
    post({ type: "panel_rect", x: Math.floor(r.left), y: Math.floor(r.top), width: Math.ceil(r.width), height: Math.ceil(r.height) });
  }, 30);
}

/* ------------------------------------------------------------------ sidebar */

function chatItem(c) {
  const it = el("div", "item" + (S.conv && S.conv.id === c.id ? " current" : ""));
  it.dataset.conv = c.id;
  if (c.busy || S.busy[c.id]) it.append(el("span", "busy"));
  const waiting = Object.values(S.approvals).some((a) => a.conv === c.id);
  const label = el("span", "label", c.title || "New chat");
  it.append(label);
  if (waiting) it.append(icon("shield"));
  const more = el("button", "mini more");
  more.title = "More";
  more.append(icon("more"));
  more.addEventListener("click", (ev) => { ev.stopPropagation(); chatMenu(c, more); });
  it.append(more);
  it.addEventListener("click", () => openChat(c.id));
  it.addEventListener("contextmenu", (ev) => { ev.preventDefault(); chatMenu(c, ev); });
  it.addEventListener("dblclick", () => renameInline(it, c));
  it.title = c.title + (c.updated ? " · " + relTime(c.updated) : "");
  return it;
}

function renderSidebar() {
  const convs = S.index.conversations.filter((c) => !S.search || S.search.has(c.id));
  const projects = $("projects");
  projects.replaceChildren();
  for (const p of S.index.projects) {
    const chats = convs.filter((c) => c.project === p.id);
    if (S.search && !chats.length) continue;
    const it = el("div", "item project");
    const collapsed = S.collapsed.has(p.id) && !S.search;
    const chev = icon("chev", "chev");
    chev.style.transform = collapsed ? "" : "rotate(90deg)";
    chev.style.width = chev.style.height = "10px";
    it.append(chev, icon("folder"), el("span", "label", p.name));
    const add = el("button", "mini more");
    add.title = "New chat in " + p.name;
    add.append(icon("plus"));
    add.addEventListener("click", (ev) => { ev.stopPropagation(); newChat(p.id); });
    const more = el("button", "mini more");
    more.append(icon("more"));
    more.addEventListener("click", (ev) => { ev.stopPropagation(); projectMenu(p, more); });
    it.append(add, more);
    it.addEventListener("click", () => {
      if (S.collapsed.has(p.id)) S.collapsed.delete(p.id); else S.collapsed.add(p.id);
      localStorage.setItem("collapsedProjects", JSON.stringify([...S.collapsed]));
      renderSidebar();
    });
    it.addEventListener("contextmenu", (ev) => { ev.preventDefault(); projectMenu(p, ev); });
    projects.append(it);
    if (!collapsed) {
      const box = el("div", "project-chats");
      for (const c of chats) box.append(chatItem(c));
      if (!chats.length) box.append(el("div", "empty-note", "No chats yet"));
      projects.append(box);
    }
  }
  if (!S.index.projects.length) projects.append(el("div", "empty-note", "Group chats with a folder and instructions."));
  const chats = $("chats");
  chats.replaceChildren();
  const loose = convs.filter((c) => !c.project || !project(c.project));
  for (const c of loose) chats.append(chatItem(c));
  if (!loose.length) chats.append(el("div", "empty-note", S.search ? "No matching chats" : "No chats yet"));
}

function closeMenu() { $("menu").hidden = true; $("menu").replaceChildren(); sendPanelRect(); }
function showMenu(items, at) {
  const m = $("menu");
  m.replaceChildren();
  for (const item of items) {
    if (item === "-") { m.append(el("div", "sep")); continue; }
    if (item.label) { m.append(el("div", "menu-label", item.label)); continue; }
    const b = el("button", item.danger ? "danger" : "", item.text);
    b.addEventListener("click", (ev) => {
      ev.stopPropagation();
      if (item.confirm && !b.dataset.armed) { b.dataset.armed = "1"; b.textContent = item.confirm; return; }
      closeMenu();
      item.run();
    });
    m.append(b);
  }
  m.hidden = false;
  let x, y;
  if (at instanceof Element) { const r = at.getBoundingClientRect(); x = r.left; y = r.bottom + 4; }
  else { x = at.clientX; y = at.clientY; }
  const w = m.offsetWidth, h = m.offsetHeight;
  m.style.left = Math.min(x, innerWidth - w - 8) + "px";
  m.style.top = (y + h > innerHeight - 8 ? Math.max(8, y - h - 8) : y) + "px";
}

function chatMenu(c, at) {
  const items = [{ text: "Rename", run: () => { const it = document.querySelector('.item[data-conv="' + CSS.escape(c.id) + '"]'); if (it) renameInline(it, c); } }];
  if (S.index.projects.length) {
    items.push("-", { label: "Move to" });
    for (const p of S.index.projects) if (p.id !== c.project) items.push({ text: p.name, run: () => post({ type: "move", conv: c.id, project: p.id }) });
    if (c.project) items.push({ text: "No project", run: () => post({ type: "move", conv: c.id, project: "" }) });
  }
  items.push("-", { text: "Delete chat", danger: true, confirm: "Click again to delete", run: () => {
    if (c.busy || S.busy[c.id]) { toast("Stop the agent before deleting this chat."); return; }
    post({ type: "delete", conv: c.id });
    if (S.conv && S.conv.id === c.id) newChat(null);
  } });
  showMenu(items, at);
}

function projectMenu(p, at) {
  showMenu([
    { text: "New chat in project", run: () => newChat(p.id) },
    { text: "Edit project…", run: () => projectSheet(p) },
    "-",
    { text: "Delete project", danger: true, confirm: "Click again (chats are kept)", run: () => post({ type: "project_delete", id: p.id }) },
  ], at);
}

function renameInline(it, c) {
  const label = it.querySelector(".label");
  const input = el("input");
  input.value = c.title || "";
  input.className = "label";
  input.style.cssText = "border:0;background:var(--surface);border-radius:5px;padding:1px 4px;outline:2px solid var(--accent-soft)";
  label.replaceWith(input);
  input.focus();
  input.select();
  const done = (save) => {
    if (save && input.value.trim() && input.value.trim() !== c.title) post({ type: "rename", conv: c.id, title: input.value.trim() });
    renderSidebar();
  };
  input.addEventListener("keydown", (ev) => {
    ev.stopPropagation();
    if (ev.key === "Enter") done(true);
    if (ev.key === "Escape") done(false);
  });
  input.addEventListener("blur", () => done(true));
  input.addEventListener("click", (ev) => ev.stopPropagation());
}

function projectSheet(p) {
  S.editingProject = p ? p.id : null;
  $("project-sheet-title").textContent = p ? "Edit project" : "New project";
  $("project-name").value = p ? p.name : "";
  $("project-folder").value = p ? p.folder : "";
  $("project-instructions").value = p ? p.instructions : "";
  $("project-delete").hidden = !p;
  $("sheet-layer").hidden = false;
  sendPanelRect();
  $("project-name").focus();
}
function closeSheet() { $("sheet-layer").hidden = true; $("input").focus(); sendPanelRect(); }

/* ------------------------------------------------------------------ header, model picker, setup */

function enabledProviders() { return (S.providers.providers || []).filter((p) => p.enabled); }

function selection() {
  const list = enabledProviders();
  let pid = S.conv && S.conv.provider;
  let model = S.conv && S.conv.model;
  let p = list.find((x) => x.id === pid);
  if (!p) { p = list.find((x) => x.id === S.providers.current) || list.find((x) => x.ready) || list[0]; model = null; }
  if (!p) return null;
  return { provider: p, model: model || p.model || (p.models && p.models[0]) || "" };
}

function renderModels() {
  const sel = $("model");
  sel.replaceChildren();
  const cur = selection();
  for (const p of enabledProviders()) {
    const group = el("optgroup");
    group.label = p.name + (p.ready ? "" : " (needs setup)");
    const models = [...new Set([p.model, ...(p.models || [])].filter(Boolean))];
    if (!models.length) models.push("");
    for (const m of models) {
      const o = el("option", null, m || p.name);
      o.value = p.id + "\u0001" + m;
      if (cur && cur.provider.id === p.id && cur.model === m) o.selected = true;
      group.append(o);
    }
    sel.append(group);
  }
  const fetch = el("option", null, "Refresh model list…");
  fetch.value = "\u0002fetch";
  sel.append(fetch);
  sel.hidden = !enabledProviders().length;
  renderSetup();
}

function renderSetup() {
  const box = $("setup");
  box.replaceChildren();
  const cur = selection();
  if (cur && cur.provider.ready) { box.hidden = true; return; }
  const card = el("div", "setup-card");
  const body = el("div");
  body.append(el("h3", null, cur ? cur.provider.name + " needs setting up" : "Connect a model provider"),
              el("p", null, cur ? (cur.provider.why || "Finish its setup in Settings.") :
                "Sign in with ChatGPT, add a Claude, OpenAI, Venice or SubQ key, or use Claude Code or a local Ollama."));
  const b = el("button", "primary", "Open Agent settings");
  b.addEventListener("click", () => post({ type: "open_settings" }));
  body.append(b);
  card.append(icon("alert"), body);
  box.append(card);
  box.hidden = false;
}

function renderHeader() {
  const meta = S.conv ? convMeta(S.conv.id) : null;
  $("chat-title").textContent = (meta && meta.title) || (S.conv && S.conv.title) || "New chat";
  const pid = S.conv ? S.conv.project : S.draftProject;
  const p = pid && project(pid);
  $("crumb-project").textContent = p ? p.name : "";
  const busy = S.conv && S.busy[S.conv.id];
  $("send").hidden = !!busy;
  $("stop").hidden = !busy;
  updateSend();
}

function updateSend() {
  const has = $("input").value.trim() || S.attachments.some((a) => a.data);
  $("send").disabled = !has || S.attachments.some((a) => !a.data);
}

/* ------------------------------------------------------------------ the thread */

function resultsFor(conv) {
  const map = {};
  for (const m of conv.messages || [])
    for (const b of blocksOf(m.content))
      if ((b.type === "tool_result" || b.type === "cli_tool_result") && b.tool_use_id) map[b.tool_use_id] = b;
  return Object.assign(map, S.results);
}

function toolLabel(name, input, running) {
  const n = shortName(name);
  input = input || {};
  const L = {
    run_command: [running ? "Running" : "Ran", "terminal", input.command],
    vm_screenshot: ["Looked at its computer", "eye"],
    vm_click: ["Clicked at " + input.x + ", " + input.y, "cursor"],
    vm_type: ["Typed “" + clip(input.text, 40) + "”", "keyboard"],
    vm_key: ["Pressed " + (input.key || "a key"), "keyboard"],
    vm_scroll: ["Scrolled " + (input.direction || ""), "cursor"],
    browser_open: [(running ? "Opening " : "Opened ") + host(input.url), "globe"],
    browser_read: ["Read the page", "globe"],
    browser_screenshot: ["Looked at the browser", "eye"],
    screen_screenshot: ["Looked at your screen", "eye"],
    screen_click: ["Clicked on your screen", "cursor"],
    screen_type: ["Typed on your screen", "keyboard"],
    screen_key: ["Pressed " + (input.key || "a key") + " on your screen", "keyboard"],
    delegate: [(running ? "Running " : "Ran ") + ((input.tasks || []).length || "") + " sub-agents", "people"],
    generate_image: [running ? "Creating an image" : "Created an image", "image"],
  }[n];
  if (L) return { text: L[0], icon: L[1], code: L[2] };
  return { text: (running ? "Using " : "Used ") + n.replace(/_/g, " "), icon: "tool" };
}

function stepEl(id, iconName, labelNode, state, fill) {
  const s = el("div", "step" + (state ? " " + state : "") + (S.open.has(id) ? " open" : ""));
  s.dataset.step = id;
  const head = el("div", "step-head");
  head.append(state === "running" ? el("span", "icon state") : icon(iconName, "state"), labelNode, icon("chev", "chev"));
  const body = el("div", "step-body");
  let filled = false;
  const fillOnce = () => { if (!filled) { filled = true; fill(body); } };
  if (S.open.has(id)) fillOnce();
  head.addEventListener("click", () => {
    if (s.classList.toggle("open")) { S.open.add(id); fillOnce(); } else S.open.delete(id);
  });
  s.append(head, body);
  s._refill = () => { body.replaceChildren(); filled = false; if (s.classList.contains("open")) fillOnce(); };
  return s;
}

function resultView(body, block, streamed) {
  if (streamed && !block) {
    const io = el("div", "io");
    io.append(el("div", "io-label", "Output"), el("pre", null, streamed));
    body.append(io);
    return;
  }
  if (!block) return;
  const io = el("div", "io");
  io.append(el("div", "io-label", block.is_error ? "Error" : "Result"));
  const content = block.content !== undefined ? block.content : block.text;
  for (const b of blocksOf(content)) {
    if (b.type === "image" && b.source && b.source.data) {
      const img = el("img");
      img.src = "data:" + (b.source.media_type || "image/png") + ";base64," + b.source.data;
      io.append(img);
    } else if (b.type === "text" || typeof b.text === "string") io.append(el("pre", null, b.text || ""));
  }
  body.append(io);
}

function toolStep(block, results) {
  const res = results[block.id];
  const running = !res;
  const lab = toolLabel(block.name, block.input, running && S.conv && S.busy[S.conv.id]);
  const label = el("span", "label");
  label.append(document.createTextNode(lab.text + (lab.code ? " " : "")));
  if (lab.code) label.append(el("code", null, clip(lab.code, 90)));
  const state = res ? (res.is_error ? "error" : "") : (S.conv && S.busy[S.conv.id] ? "running" : "");
  const step = stepEl("t:" + block.id, lab.icon, label, state, (body) => {
    const input = block.input || {};
    if (shortName(block.name) === "run_command") {
      const io = el("div", "io");
      io.append(el("div", "io-label", input.reason ? input.reason : "Command"), el("pre", null, input.command || ""));
      body.append(io);
    } else if (shortName(block.name) !== "delegate" && Object.keys(input).length) {
      const io = el("div", "io");
      io.append(el("div", "io-label", "Input"), el("pre", null, JSON.stringify(input, null, 2)));
      body.append(io);
    }
    resultView(body, results[block.id] || S.results[block.id], S.output[block.id]);
  });
  step.dataset.tool = block.id;
  step.dataset.name = block.name || "";
  return step;
}

function subagentCards(toolId) {
  const subs = (S.conv && S.conv.subagents) || {};
  const ids = Object.keys(subs).filter((k) => subs[k].parent_tool === toolId);
  if (!ids.length) return null;
  const grid = el("div", "subagents");
  grid.dataset.delegate = toolId;
  for (const id of ids) grid.append(subagentCard(id, subs[id]));
  return grid;
}

function subagentCard(id, sa) {
  const card = el("div", "subagent" + (S.expanded.has(id) ? " expanded" : ""));
  card.dataset.run = id;
  const head = el("div", "sa-head");
  const status = sa.status || "running";
  card.dataset.status = status;
  head.append(status === "running" ? el("span", "icon state") : icon(status === "done" ? "check" : "close"),
              el("span", "label", sa.title || "Sub-agent"),
              el("span", "sa-status " + status, status === "running" ? "Working" : status === "done" ? "Done" : "Stopped"));
  if (status === "running") {
    const sp = head.firstChild;
    sp.style.cssText = "border-radius:50%;border:1.6px solid var(--line-strong);border-top-color:var(--accent);-webkit-mask:none;background:none;animation:spin .8s linear infinite;width:13px;height:13px";
  }
  card.append(head);
  const msgs = sa.messages || [];
  const lastText = S.subLive[id] || sa.report || textOf((msgs.filter((m) => m.role === "assistant").pop() || {}).content);
  if (!S.expanded.has(id)) card.append(el("div", "sa-preview", clip(plainText(lastText), 220) || (status === "running" ? "Starting…" : "")));
  else {
    const body = el("div", "sa-body");
    const fake = { messages: msgs, subagents: {} };
    renderMessages(body, fake, true);
    if (S.subLive[id]) { const p = el("div", "prose"); p.innerHTML = Markdown.render(S.subLive[id]); body.append(p); }
    card.append(body);
  }
  card.addEventListener("click", (ev) => {
    if (ev.target.closest("a, button, .step-head")) return;
    if (S.expanded.has(id)) S.expanded.delete(id); else S.expanded.add(id);
    card.replaceWith(subagentCard(id, (S.conv.subagents || {})[id] || sa));
  });
  return card;
}

function userMessage(m, index, editable) {
  const blocks = blocksOf(m.content);
  const text = blocks.filter((b) => b.type === "text").map((b) => b.text).join("\n");
  const images = blocks.filter((b) => b.type === "image" && b.source && b.source.data);
  if (!text.trim() && !images.length) return null;
  const wrap = el("div", "msg user");
  wrap.dataset.index = index;
  if (images.length) {
    const row = el("div", "bubble-images");
    for (const b of images) { const img = el("img"); img.src = "data:" + (b.source.media_type || "image/png") + ";base64," + b.source.data; row.append(img); }
    wrap.append(row);
  }
  if (text.trim()) wrap.append(el("div", "bubble", text));
  const row = actions(text);
  if (editable && text.trim()) {
    row.append(actionButton("pencil", "Edit", () => editMessage(wrap, index, text)));
  }
  wrap.append(row);
  return wrap;
}

function actionButton(name, title, fn) {
  const b = el("button");
  b.title = title;
  b.append(icon(name));
  b.addEventListener("click", fn);
  return b;
}

function actions(text, retryIndex) {
  const row = el("div", "msg-actions");
  row.append(actionButton("copy", "Copy", () => { post({ type: "copy", text }); toast("Copied"); }));
  if (retryIndex !== undefined) row.append(actionButton("retry", "Try again", () => rewind(retryIndex, null)));
  return row;
}

function idle() { return S.conv && !S.busy[S.conv.id]; }

/* Sends a message again from the given point, after removing everything from there on. */
function rewind(index, text) {
  if (!idle()) return;
  post({ type: "rewind", conv: S.conv.id, index, text });
}

function editMessage(wrap, index, text) {
  const box = el("div", "edit-box");
  const area = el("textarea");
  area.value = text;
  area.rows = Math.min(10, text.split("\n").length + 1);
  const row = el("div", "edit-row");
  const cancel = el("button", "text-button", "Cancel");
  const save = el("button", "primary", "Send");
  row.append(cancel, save);
  box.append(area, row);
  const old = Array.from(wrap.children);
  wrap.replaceChildren(box);
  area.focus();
  area.setSelectionRange(area.value.length, area.value.length);
  const restore = () => { wrap.replaceChildren(...old); $("input").focus(); };
  cancel.addEventListener("click", restore);
  const go = () => { if (area.value.trim()) rewind(index, area.value.trim()); };
  save.addEventListener("click", go);
  area.addEventListener("keydown", (ev) => {
    if (ev.key === "Enter" && !ev.shiftKey && !ev.isComposing) { ev.preventDefault(); go(); }
    else if (ev.key === "Escape") { ev.preventDefault(); ev.stopPropagation(); restore(); }
  });
}

// One assistant "response" spans every assistant message between two things the person said.
function renderMessages(root, conv, nested) {
  const results = resultsFor(conv);
  const msgs = conv.messages || [];
  let lastUser = -1;
  msgs.forEach((m, i) => { if (m.role === "user" && userText(m) !== null) lastUser = i; });
  const canEdit = !nested && S.conv === conv && idle();
  let response = null, steps = null, text = [], responseUser = -1;
  const finish = () => {
    if (response) response.append(actions(text.join("\n\n"), canEdit && responseUser === lastUser ? lastUser : undefined));
    response = null;
    steps = null;
    text = [];
  };
  const ensure = () => {
    if (!response) { response = el("div", "msg assistant"); root.append(response); }
    return response;
  };
  const stepBox = () => {
    if (!steps) { steps = el("div", "steps"); ensure().append(steps); }
    return steps;
  };
  msgs.forEach((m, i) => {
    if (m.role === "user") {
      const u = userMessage(m, i, canEdit && i === lastUser);
      if (u) { finish(); root.append(u); responseUser = i; }
      return;
    }
    for (const b of blocksOf(m.content)) {
      if (b.type === "thinking" || b.type === "openai_reasoning") {
        const t = b.thinking || b.text || "";
        if (!t.trim()) continue;
        stepBox().append(stepEl("k:" + hashStr(t), "brain", el("span", "label", "Thought"), "",
                                (body) => body.append(el("div", "thinking-text", t))));
      } else if (b.type === "tool_use" || b.type === "cli_tool_use") {
        stepBox().append(toolStep(b, results));
        const pic = shortName(b.name) === "generate_image" && generatedImage(results[b.id]);
        if (pic) { ensure().append(pic); steps = null; }
        if (shortName(b.name) === "delegate" && !nested) {
          const cards = subagentCards(b.id);
          if (cards) stepBox().append(cards);
        }
      } else if (b.type === "text" && (b.text || "").trim()) {
        const p = el("div", "prose");
        p.innerHTML = Markdown.render(b.text);
        ensure().append(p);
        text.push(b.text);
        steps = null; // later steps start a new group below this text
      } else if (b.type === "note" && b.text) {
        ensure().append(el("div", "notice info", b.text));
      }
    }
  });
  finish();
}

/* A message the person wrote (not tool results): its text, or null. */
function userText(m) {
  const blocks = blocksOf(m.content);
  const text = blocks.filter((b) => b.type === "text").map((b) => b.text).join("\n");
  const images = blocks.filter((b) => b.type === "image" && b.source && b.source.data);
  return text.trim() || images.length ? text : null;
}

function hashStr(s) {
  let h = 0;
  for (let i = 0; i < Math.min(s.length, 400); i++) h = (h * 31 + s.charCodeAt(i)) | 0;
  return (h >>> 0).toString(36) + s.length;
}

function renderThread(keepScroll) {
  const pin = keepScroll ? nearBottom() : true;
  const thread = $("thread");
  thread.replaceChildren();
  const empty = !S.conv || !(S.conv.messages || []).length;
  $("welcome").hidden = !empty;
  if (empty) {
    const pid = S.conv ? S.conv.project : S.draftProject;
    const p = pid && project(pid);
    $("welcome-title").textContent = p ? p.name : greeting();
    $("welcome-sub").textContent = p ? (p.folder ? "Commands run in " + p.folder : "A project chat") :
      "Ask anything. It can run commands with your approval, browse in its own computer and look at your screen.";
  }
  if (S.conv) renderMessages(thread, S.conv, false);
  renderLive();
  renderHeader();
  if (pin) toBottom();
}

function greeting() {
  const h = new Date().getHours();
  return h < 5 ? "Working late?" : h < 12 ? "Good morning" : h < 18 ? "Good afternoon" : "Good evening";
}

/* Tokens arrive far faster than a reader follows; the answer is laid out at most every 50 ms, on a frame. */
let liveFrame = 0, liveTimer = 0, liveAt = 0;
function scheduleLive() {
  if (liveFrame || liveTimer) return;
  const wait = Math.max(0, 50 - (performance.now() - liveAt));
  liveTimer = setTimeout(() => {
    liveTimer = 0;
    liveFrame = requestAnimationFrame(() => { liveFrame = 0; liveAt = performance.now(); renderLive(); });
  }, wait);
}

/* The live area is patched in place while text streams: the answer's blocks that did not change keep their
 * nodes, so nothing restarts its animation, loses its selection or flashes. */
const liveDom = { msg: null, stepsKey: "", steps: null, prose: null, typing: null, extrasKey: "", extras: null };

function liveReset() {
  liveDom.msg = liveDom.steps = liveDom.prose = liveDom.typing = liveDom.extras = null;
  liveDom.stepsKey = liveDom.extrasKey = "";
  liveDom.extras = el("div");
  $("live").replaceChildren(liveDom.extras);
}

function patchProse(host, md) {
  const tpl = document.createElement("template");
  tpl.innerHTML = Markdown.render(md);
  const next = Array.from(tpl.content.children);
  const old = Array.from(host.children);
  for (let i = 0; i < next.length; i++) {
    const html = next[i].outerHTML;
    if (old[i] && old[i]._src === html) continue;
    next[i]._src = html;
    if (old[i]) host.replaceChild(next[i], old[i]); else host.append(next[i]);
    old[i] = next[i];
  }
  for (let i = next.length; i < old.length; i++) old[i].remove();
  for (const c of host.querySelectorAll(".cursor")) c.classList.remove("cursor");
  let last = host.lastElementChild;
  while (last && /^(UL|OL|BLOCKQUOTE)$/.test(last.tagName) && last.lastElementChild) last = last.lastElementChild;
  if (last && !/^(TABLE|PRE|DIV|HR)$/.test(last.tagName)) last.classList.add("cursor");
}

function renderLive() {
  const pin = nearBottom();
  const box = $("live");
  const id = S.conv && S.conv.id;
  const busy = id && S.busy[id];
  const L = S.live;
  const pending = Object.values(S.approvals).filter((a) => a.conv === id);
  if (!liveDom.extras || !box.contains(liveDom.extras)) liveReset();

  if (L && (L.thinking || L.text || L.tools.length)) {
    if (liveDom.typing) { liveDom.typing.remove(); liveDom.typing = null; }
    if (!liveDom.msg) {
      liveDom.msg = el("div", "msg assistant enter");
      liveDom.steps = el("div");
      liveDom.prose = el("div", "prose cursor-host");
      liveDom.msg.append(liveDom.steps, liveDom.prose);
      box.prepend(liveDom.msg);
    }
    const stepsKey = (L.thinking ? (L.text ? "T" : "t") : "") + "|" + L.tools.map((t) => t.id).join(",");
    if (stepsKey !== liveDom.stepsKey) {
      liveDom.stepsKey = stepsKey;
      liveDom.steps.replaceChildren();
      if (L.thinking) {
        const st = el("div", "steps");
        st.append(stepEl("live-thinking", "brain", el("span", "label", L.text ? "Thought" : "Thinking…"), L.text ? "" : "running",
                         (body) => body.append(el("div", "thinking-text live-thinking-text", L.thinking))));
        liveDom.steps.append(st);
      }
      for (const t of L.tools) {
        const st = el("div", "steps");
        const lab = toolLabel(t.name, {}, true);
        st.append(stepEl("live:" + t.id, lab.icon, el("span", "label", lab.text + "…"), "running", () => {}));
        liveDom.steps.append(st);
      }
    }
    const thinking = liveDom.steps.querySelector(".live-thinking-text");
    if (thinking && thinking.textContent !== L.thinking) thinking.textContent = L.thinking;
    if (L.text) patchProse(liveDom.prose, L.text);
  } else {
    if (liveDom.msg) { liveDom.msg.remove(); liveDom.msg = null; liveDom.stepsKey = ""; }
    const wantTyping = busy && !pending.length;
    if (wantTyping && !liveDom.typing) {
      liveDom.typing = el("div", "msg assistant enter");
      const dots = el("div", "typing");
      dots.append(el("span"), el("span"), el("span"));
      liveDom.typing.append(dots);
      box.prepend(liveDom.typing);
    } else if (!wantTyping && liveDom.typing) { liveDom.typing.remove(); liveDom.typing = null; }
  }

  const notices = (S.notices || []).filter((n) => n.conv === id);
  const extrasKey = pending.map((a) => a.id).join(",") + "|" + notices.map((n) => n.text).join("\u0001");
  if (extrasKey !== liveDom.extrasKey) {
    liveDom.extrasKey = extrasKey;
    liveDom.extras.replaceChildren();
    for (const a of pending) liveDom.extras.append(approvalCard(a));
    for (const n of notices) liveDom.extras.append(el("div", "notice", n.text));
  }
  if (pin) toBottom();
}

function approvalCard(a) {
  const card = el("div", "approval");
  const h = el("h4");
  const iconName = { command: "terminal", url: "globe", screen: "eye", desktop: "cursor" }[a.kind] || "shield";
  h.append(icon(iconName), document.createTextNode(a.title || "Allow this?"));
  card.append(h);
  const sub = { command: "The agent wants to run this on your computer:", url: "The agent wants to open:",
                screen: "", desktop: "The agent wants to control an app on your desktop:" }[a.kind];
  if (sub) card.append(el("div", "muted", sub));
  if (a.detail) card.append(el("div", "detail" + (a.kind === "screen" || a.kind === "desktop" ? " plain" : ""), a.detail));
  const buttons = el("div", "buttons");
  const btn = (text, cls, decision) => {
    const b = el("button", cls, text);
    b.addEventListener("click", () => {
      post({ type: "approve", id: a.id, decision, kind: a.kind, pattern: a.pattern || "", conv: a.conv });
      card.classList.add("done");
      buttons.replaceChildren(el("span", "result", decision === "deny" ? "Denied" : "Allowed"));
    });
    return b;
  };
  const onceText = { command: "Run once", url: "Open once", screen: "Allow once", desktop: "Allow once" }[a.kind] || "Allow once";
  buttons.append(btn(onceText, "primary", "once"));
  if (a.pattern) {
    const always = { command: "Always allow “" + a.pattern + "”", url: "Always allow " + a.pattern,
                     desktop: "Allow " + a.pattern + " in this chat" }[a.kind];
    if (always) buttons.append(btn(always, "text-button", "always"));
  }
  buttons.append(btn("Deny", "text-button danger", "deny"));
  card.append(buttons);
  return card;
}

/* ------------------------------------------------------------------ actions */

function openChat(id) {
  if (S.conv && S.conv.id === id) return;
  S.live = null;
  S.subLive = {};
  S.results = {};
  S.output = {};
  post({ type: "open", conv: id });
}

function newChat(projectId) {
  S.conv = null;
  S.draftProject = projectId || null;
  S.live = null;
  S.results = {};
  S.output = {};
  post({ type: "new_chat", project: projectId || "" });
  renderSidebar();
  renderModels();
  renderThread();
  $("input").focus();
}

function send() {
  let text = $("input").value.trim();
  const images = S.attachments.filter((a) => a.data).map((a) => ({ media_type: a.media_type, data: a.data }));
  if ((!text && !images.length) || (S.conv && S.busy[S.conv.id])) return;
  const cur = selection();
  if (!cur) { toast("Connect a model provider in Settings first."); return; }
  if (S.sel && !$("selection").hidden && text) {
    text = "About this text:\n\n" + S.sel.split("\n").map((l) => "> " + l).join("\n") + "\n\n" + text;
    hideSelection();
  }
  const msg = { type: "send", text, images, provider: cur.provider.id, model: cur.model };
  if (S.imageMode) { msg.make_image = true; setImageMode(false); }
  if (S.quick) closeQuick();
  setMini(false);
  if (S.conv) msg.conv = S.conv.id; else msg.project = S.draftProject || "";
  if (S.conv) S.busy[S.conv.id] = true;
  S.notices = (S.notices || []).filter((n) => !S.conv || n.conv !== S.conv.id);
  post(msg);
  $("input").value = "";
  S.attachments = [];
  renderAttachments();
  autosize();
  renderHeader();
}

function autosize() {
  const t = $("input");
  t.style.height = "auto";
  t.style.height = Math.min(t.scrollHeight, 240) + "px";
  updateSend();
}

function renderAttachments() {
  const box = $("attachments");
  box.replaceChildren();
  S.attachments.forEach((a, i) => {
    if (!a.data) { box.append(el("div", "attachment loading")); return; }
    const w = el("div", "attachment");
    const img = el("img");
    img.src = "data:" + a.media_type + ";base64," + a.data;
    const x = el("button");
    x.title = "Remove";
    x.append(icon("close"));
    x.addEventListener("click", () => { S.attachments.splice(i, 1); renderAttachments(); });
    w.append(img, x);
    box.append(w);
  });
  updateSend();
}

function addImageFile(file) {
  if (!/^image\/(png|jpeg|gif|webp)$/.test(file.type)) return;
  if (file.size > 8 * 1024 * 1024) { toast("Images up to 8 MB can be attached."); return; }
  const a = { media_type: file.type, data: null };
  S.attachments.push(a);
  renderAttachments();
  const r = new FileReader();
  r.onload = () => { a.data = String(r.result).split(",")[1]; renderAttachments(); };
  r.readAsDataURL(file);
}

/* ------------------------------------------------------------------ VM panel */

function renderVm() {
  const v = S.vm || {};
  const st = v.state || "stopped";
  $("vm-dot").className = "dot " + (st === "running" ? "running" : st === "starting" || st === "stopping" ? "starting" : st === "failed" ? "failed" : "");
  $("vm-button").classList.toggle("on", S.vmOpen);
  document.body.classList.toggle("vm-open", S.vmOpen);
  $("vm-panel").hidden = !S.vmOpen;
  const pill = $("vm-state");
  pill.textContent = { running: "Running", starting: "Starting", stopping: "Shutting down", failed: "Failed", stopped: "Off" }[st] || st;
  pill.className = "pill " + st;
  $("vm-start").hidden = st === "running" || st === "starting" || st === "stopping";
  $("vm-start").disabled = v.available === false;
  $("vm-stop").hidden = st !== "running";
  $("vm-viewer").hidden = !(st === "running" && v.viewer);
  $("vm-hint").textContent = st === "running" ? "Click into the screen to use it yourself. Esc gives the keyboard back."
    : v.available === false ? "" : "The agent starts it when it needs a browser or desktop.";
  const empty = $("vm-empty");
  if (st === "running") { empty.textContent = $("vm-frame").getAttribute("src") ? "" : "Waiting for the screen…"; }
  else {
    $("vm-frame").removeAttribute("src");
    empty.textContent = v.available === false ? (v.why || "The agent's computer is not set up. See Settings > Agent.") :
      st === "starting" ? "Starting the agent's computer…" :
      st === "failed" ? (v.error || "It could not start.") : "The agent's computer is off. It starts when the agent needs it, or press Start.";
  }
}

function toggleVm(on) {
  S.vmOpen = on;
  post({ type: "vm_view", on });
  renderVm();
}

function vmPoint(ev) {
  const img = $("vm-frame");
  const r = img.getBoundingClientRect();
  if (!img.naturalWidth || !r.width) return null;
  return {
    x: Math.round(((ev.clientX - r.left) / r.width) * img.naturalWidth),
    y: Math.round(((ev.clientY - r.top) / r.height) * img.naturalHeight),
  };
}

const KEY_NAMES = { Enter: "Return", Backspace: "BackSpace", Tab: "Tab", Escape: "Escape", Delete: "Delete", ArrowUp: "Up",
                    ArrowDown: "Down", ArrowLeft: "Left", ArrowRight: "Right", Home: "Home", End: "End", PageUp: "Prior",
                    PageDown: "Next", Insert: "Insert", " ": "space" };

function vmKey(ev) {
  if (ev.key === "Escape" && !ev.shiftKey) { $("vm-screen").blur(); $("input").focus(); return; } // Shift+Esc sends Esc
  if (["Shift", "Control", "Alt", "Meta", "CapsLock"].includes(ev.key)) return;
  ev.preventDefault();
  ev.stopPropagation();
  const mods = [ev.ctrlKey && "ctrl", ev.altKey && "alt", ev.metaKey && "super"].filter(Boolean);
  if (!mods.length && ev.key.length === 1) { post({ type: "vm_input", action: "desktop.type", text: ev.key }); return; }
  let name = KEY_NAMES[ev.key] || (/^F\d{1,2}$/.test(ev.key) ? ev.key : ev.key.length === 1 ? ev.key.toLowerCase() : null);
  if (!name) return;
  if (ev.shiftKey && (mods.length || ev.key.length > 1)) mods.push("shift");
  post({ type: "vm_input", action: "desktop.key", key: [...mods, name].join("+") });
}

/* ------------------------------------------------------------------ events from C */

function onEvent(e) {
  switch (e.type) {
    case "theme": applyTheme(e); break;
    case "shown": shown(e); break;
    case "window_state": setMaximized(e.maximized === "1"); break;
    case "hidden": document.body.classList.remove("shown"); closeMenu(); S.hiddenAt = Date.now(); break;
    case "providers": S.providers = e.providers || { providers: [] }; renderModels(); break;
    case "status":
      S.status = e;
      if (e.vm) S.vm = e.vm;
      $("mic").hidden = !e.voice;
      $("mic").title = e.voice ? "Dictate (Vosk, on this computer)" : (e.voice_why || "");
      renderVm();
      break;
    case "index":
      S.index = e.index || { conversations: [], projects: [] };
      for (const c of S.index.conversations) S.busy[c.id] = !!c.busy;
      renderSidebar();
      renderHeader();
      break;
    case "conversation": {
      const c = e.conversation;
      if (!c) break;
      const switching = !S.conv || S.conv.id !== c.id;
      if (switching) { S.live = null; S.subLive = {}; S.results = {}; S.output = {}; }
      S.conv = c;
      if (!c.subagents) c.subagents = {};
      S.busy[c.id] = !!c.busy;
      S.draftProject = null;
      renderSidebar();
      renderModels();
      renderThread(!switching);
      break;
    }
    case "cleared":
      if (S.conv) { S.conv = null; S.draftProject = e.project || null; renderThread(); renderModels(); renderSidebar(); }
      break;
    case "user_message":
      if (S.conv && S.conv.id === e.conv && e.message) { S.conv.messages.push(e.message); S.busy[e.conv] = true; renderThread();
        const mine = $("thread").querySelectorAll(".msg.user"); if (mine.length) mine[mine.length - 1].classList.add("enter"); }
      break;
    case "delta": {
      if (!S.conv || S.conv.id !== e.conv) break;
      if (e.parent_tool) {
        S.subLive[e.run] = (S.subLive[e.run] || "") + (e.kind === "text" ? e.text : "");
        updateSubagent(e.run);
        break;
      }
      S.live = S.live || { thinking: "", text: "", tools: [] };
      if (e.kind === "thinking") S.live.thinking += e.text; else S.live.text += e.text;
      scheduleLive();
      break;
    }
    case "tool_start":
      if (!S.conv || S.conv.id !== e.conv || e.parent_tool) break;
      S.live = S.live || { thinking: "", text: "", tools: [] };
      S.live.tools.push({ id: e.id, name: e.name });
      scheduleLive();
      break;
    case "message":
      if (!S.conv || S.conv.id !== e.conv) break;
      if (e.parent_tool) {
        const sa = S.conv.subagents[e.run];
        if (sa) { (sa.messages = sa.messages || []).push(e.message); }
        delete S.subLive[e.run];
        updateSubagent(e.run);
        break;
      }
      S.conv.messages.push(e.message);
      S.live = null;
      renderThread(true);
      break;
    case "tool_output":
      S.output[e.id] = (S.output[e.id] || "") + e.text;
      if (S.output[e.id].length > 60000) S.output[e.id] = S.output[e.id].slice(-60000);
      refreshStep(e.id);
      break;
    case "tool_result":
      if (e.block) { S.results[e.block.tool_use_id] = e.block; if (!e.parent_tool) refreshStep(e.block.tool_use_id, true); }
      break;
    case "run_state":
      if (e.parent_tool) break;
      S.busy[e.conv] = !!e.busy;
      if (!e.busy && S.conv && S.conv.id === e.conv) {
        S.live = null;
        renderThread(true);
        if (document.activeElement === document.body || !document.activeElement) $("input").focus();
      }
      renderSidebar();
      renderHeader();
      break;
    case "error":
      if (e.parent_tool) break;
      S.notices = (S.notices || []).concat([{ conv: e.conv, text: e.message }]);
      if (S.conv && S.conv.id === e.conv) renderLive(); else toast(e.message);
      break;
    case "subagent":
      if (!S.conv || S.conv.id !== e.conv) break;
      S.conv.subagents[e.run] = { title: e.title, parent_tool: e.parent_tool, status: "running", messages: [] };
      updateDelegate(e.parent_tool);
      break;
    case "subagent_state":
      if (!S.conv || S.conv.id !== e.conv || !S.conv.subagents[e.run]) break;
      S.conv.subagents[e.run].status = e.status;
      updateSubagent(e.run);
      break;
    case "approval":
      S.approvals[e.id] = e;
      if (!S.conv || S.conv.id !== e.conv) toast("A chat needs your approval: " + (e.title || ""));
      renderLive();
      renderSidebar();
      break;
    case "approval_done":
      delete S.approvals[e.id];
      renderLive();
      renderSidebar();
      break;
    case "screen": {
      const i = S.attachments.findIndex((a) => a.screen && !a.data);
      if (e.error || !e.data) { if (i >= 0) S.attachments.splice(i, 1); toast(e.error || "No screenshot was taken."); }
      else if (i >= 0) S.attachments[i].data = e.data;
      else S.attachments.push({ media_type: "image/png", data: e.data, screen: true });
      renderAttachments();
      $("input").focus();
      break;
    }
    case "voice":
      if (e.ended) { S.voiceOn = false; $("mic").classList.remove("on"); $("voice-partial").textContent = ""; break; }
      if (e.final) {
        const t = $("input");
        const add = (e.text || "").trim();
        if (add) { t.value = (t.value && !/\s$/.test(t.value) ? t.value + " " : t.value) + add; autosize(); }
        $("voice-partial").textContent = "";
      } else $("voice-partial").textContent = e.text || "";
      break;
    case "vm": S.vm = e.status || S.vm; renderVm(); break;
    case "vm_frame":
      $("vm-frame").src = "data:image/png;base64," + e.data;
      $("vm-empty").textContent = "";
      break;
    case "vm_frame_error": if (S.vmOpen && (S.vm || {}).state === "running") $("vm-hint").textContent = e.error; break;
    case "search_results":
      if (e.query === $("search").value.trim()) { S.search = new Set(e.ids || []); renderSidebar(); }
      break;
    case "folder": $("project-folder").value = e.path || ""; break;
    case "project_saved": closeSheet(); if (!S.conv && !S.editingProject) newChat(e.id); break;
    case "notice": toast(e.text); break;
    case "toast": toast(e.text); break;
    case "selection": showSelection(e.text); break;
    case "quick_request":
      if (S.mode !== "app") setMini(true);
      hideSelection();
      if (!e.text) { openQuick(e.action, ""); quickDone({ error: "Select some text first, then try again." }); }
      else openQuick(e.action, e.text);
      break;
    case "quick_delta":
      if (S.quick && !S.quick.done) { S.quick.answer += e.text; scheduleQuick(); }
      break;
    case "quick_done": if (S.quick) quickDone(e); break;
  }
}

function refreshStep(id, done) {
  const step = document.querySelector('.step[data-tool="' + CSS.escape(id) + '"]');
  if (!step) return;
  if (done && shortName(step.dataset.name) === "generate_image" && !document.querySelector('.gen-image[data-tool="' + CSS.escape(id) + '"]')) {
    const pic = generatedImage(S.results[id]);
    if (pic) { pic.dataset.tool = id; (step.closest(".steps") || step).after(pic); }
  }
  if (done) {
    const res = S.results[id];
    step.classList.remove("running");
    if (res && res.is_error) step.classList.add("error");
    const st = step.querySelector(".state");
    if (st) st.replaceWith(icon(toolLabel(step.dataset.name || "", {}).icon, "state"));
  }
  if (step._refill) step._refill();
}

function updateDelegate(toolId) {
  const step = document.querySelector('.step[data-tool="' + CSS.escape(toolId) + '"]');
  if (!step) { renderThread(true); return; }
  const old = document.querySelector('.subagents[data-delegate="' + CSS.escape(toolId) + '"]');
  const cards = subagentCards(toolId);
  if (old) old.replaceWith(cards);
  else if (cards) step.after(cards);
}

/* Sub-agent cards update at most once a frame; while one streams, only its preview text changes. */
const subFrames = new Map();
function updateSubagent(run) {
  if (subFrames.has(run)) return;
  subFrames.set(run, requestAnimationFrame(() => { subFrames.delete(run); updateSubagentNow(run); }));
}

function updateSubagentNow(run) {
  const card = document.querySelector('.subagent[data-run="' + CSS.escape(run) + '"]');
  const sa = S.conv && S.conv.subagents[run];
  if (!sa) return;
  if (!card) { updateDelegate(sa.parent_tool); return; }
  const preview = card.querySelector(".sa-preview");
  if (preview && card.dataset.status === (sa.status || "running") && S.subLive[run] !== undefined) {
    preview.textContent = clip(plainText(S.subLive[run]), 220) || "Starting…";
    return;
  }
  card.replaceWith(subagentCard(run, sa));
}

window.agentReceive = (e) => {
  try { onEvent(e); } catch (err) { console.error(err); }
};

/* ------------------------------------------------------------------ wiring */

/* ------------------------------------------------------------------ the compact bar and its extras */

function setMini(on) {
  on = !!on && S.mode !== "app" && document.body.classList.contains("layer");
  if (S.mini === on) return;
  S.mini = on;
  if (on) measureMini();
  document.body.classList.toggle("compact", on);
  if (!on) requestAnimationFrame(() => { if (nearBottom()) toBottom(); });
  sendPanelRect();
}

function measureMini() {
  if (!S.mini) return;
  const h = $("composer-wrap").offsetHeight + $("extras").offsetHeight + 12;
  document.documentElement.style.setProperty("--mini-h", Math.round(Math.min(h, window.innerHeight * 0.72)) + "px");
}

function showSelection(text) {
  if (!text || (S.quick && !S.quick.done)) return;
  S.sel = text;
  $("sel-text").textContent = clip(text, 400);
  $("selection").hidden = false;
  measureMini();
}

function hideSelection() {
  if (!$("selection").hidden) post({ type: "selection_dismissed" });
  $("selection").hidden = true;
  S.sel = null;
}

const QUICK_TITLES = { explain: "Explanation", rewrite: "Rewritten", summarize: "Summary", translate: "Translation" };
function openQuick(action, text) {
  S.quick = { action, text, answer: "", done: false };
  $("quick-title").textContent = QUICK_TITLES[action] || "Answer";
  $("quick").classList.remove("error");
  $("quick-body").replaceChildren();
  $("quick-copy").hidden = $("quick-chat").hidden = true;
  $("quick").hidden = false;
  measureMini();
}

let quickFrame = 0;
function scheduleQuick() {
  if (quickFrame) return;
  quickFrame = setTimeout(() => { quickFrame = 0; if (S.quick) patchProse($("quick-body"), S.quick.answer); measureMini(); }, 50);
}

function quickDone(e) {
  S.quick.done = true;
  if (typeof e.text === "string" && e.text.length >= S.quick.answer.length) S.quick.answer = e.text;
  clearTimeout(quickFrame);
  quickFrame = 0;
  if (e.error && !S.quick.answer) {
    $("quick").classList.add("error");
    $("quick-body").textContent = e.error;
  } else {
    patchProse($("quick-body"), S.quick.answer);
    for (const c of $("quick-body").querySelectorAll(".cursor")) c.classList.remove("cursor");
    $("quick-copy").hidden = false;
    $("quick-chat").hidden = !S.quick.text;
  }
  measureMini();
}

function closeQuick() {
  if (S.quick && !S.quick.done) post({ type: "quick_stop" });
  S.quick = null;
  $("quick").hidden = true;
  measureMini();
}

function renderAway(list) {
  S.away = list || [];
  const box = $("away");
  box.replaceChildren();
  const working = (S.index.conversations || []).filter((c) => S.busy[c.id] && (!S.conv || c.id !== S.conv.id));
  if (!S.away.length && !working.length) { box.hidden = true; measureMini(); return; }
  const head = el("div", "away-head");
  head.append(icon("spark"), el("span", null, S.away.length ? "While you were away" : "Still working"), el("div", "spacer"));
  const x = el("button", "icon-button small");
  x.title = "Dismiss";
  x.append(icon("close"));
  x.addEventListener("click", () => { post({ type: "away_seen" }); S.away = []; box.hidden = true; measureMini(); $("input").focus(); });
  head.append(x);
  box.append(head);
  const row = (id, iconName, title, sub, when, cls) => {
    const it = el("div", "away-item" + (cls ? " " + cls : ""));
    const text = el("div");
    text.append(el("div", "t", title));
    if (sub) text.append(el("div", "s", sub));
    it.append(icon(iconName), text, el("span", "w", when || ""));
    it.addEventListener("click", () => {
      S.away = S.away.filter((a) => a.conv !== id);
      if (!S.away.length) post({ type: "away_seen" });
      box.hidden = true;
      setMini(false);
      openChat(id);
    });
    box.append(it);
  };
  for (const a of S.away.slice().reverse())
    row(a.conv, a.error ? "alert" : "check", a.title,
        a.error ? a.error : clip(plainText(a.answer || ""), 180) + (a.helpers ? " · " + a.helpers + " helpers" : ""),
        relTime(Math.floor((a.at || 0) / 1000)), a.error ? "error" : "");
  for (const c of working) row(c.id, "retry", c.title, "Still working…", "");
  box.hidden = false;
  measureMini();
}

function setImageMode(on) {
  S.imageMode = !!on;
  $("image-mode").classList.toggle("on", S.imageMode);
  $("input").placeholder = S.imageMode ? "Describe the image to create" : "Message Stillo Agent";
}

/* A picture from generate_image: found by its file name in the tool's result. */
function generatedImage(result) {
  if (!result || result.is_error) return null;
  const m = /\b(img_[A-Za-z0-9_-]+\.(?:png|jpg|webp))\b/.exec(textOf(result.content !== undefined ? result.content : result.text));
  if (!m) return null;
  const file = m[1];
  const fig = el("div", "gen-image");
  const img = el("img");
  img.src = "images/" + file;
  img.alt = "Created image";
  img.addEventListener("click", () => openLightbox(img.src));
  img.addEventListener("load", () => { if (img.isConnected && nearBottom() !== null && $("scroller").scrollHeight - $("scroller").scrollTop - $("scroller").clientHeight < img.height + 160) toBottom(); });
  const row = el("div", "row");
  const b = (iconName, label, fn) => { const x = el("button", "text-button small"); x.append(icon(iconName), document.createTextNode(label)); x.addEventListener("click", fn); return x; };
  row.append(b("save", "Save…", () => post({ type: "image_save", file })), b("copy", "Copy", () => post({ type: "image_copy", file })));
  fig.append(img, row);
  return fig;
}

function openLightbox(src) {
  const lb = el("div");
  lb.id = "lightbox";
  const img = el("img");
  img.src = src;
  lb.append(img);
  const close = () => { lb.remove(); document.removeEventListener("keydown", key, true); sendPanelRect(); };
  const key = (ev) => { if (ev.key === "Escape") { ev.preventDefault(); ev.stopPropagation(); close(); } };
  lb.addEventListener("click", close);
  document.addEventListener("keydown", key, true);
  document.body.append(lb);
  sendPanelRect();
}

function wire() {
  hydrateIcons(document);
  const input = $("input");
  input.addEventListener("input", autosize);
  input.addEventListener("keydown", (ev) => {
    if (ev.key === "Enter" && !ev.shiftKey && !ev.isComposing) { ev.preventDefault(); send(); }
  });
  input.addEventListener("paste", (ev) => {
    for (const item of ev.clipboardData ? ev.clipboardData.items : []) {
      if (item.kind === "file" && item.type.startsWith("image/")) { ev.preventDefault(); addImageFile(item.getAsFile()); }
    }
  });
  $("composer").addEventListener("dragover", (ev) => ev.preventDefault());
  $("composer").addEventListener("drop", (ev) => {
    ev.preventDefault();
    for (const f of ev.dataTransfer.files) addImageFile(f);
  });
  $("send").addEventListener("click", send);
  $("stop").addEventListener("click", () => { if (S.conv) post({ type: "stop", conv: S.conv.id }); });
  $("attach-screen").addEventListener("click", () => {
    S.attachments.push({ media_type: "image/png", data: null, screen: true });
    renderAttachments();
    post({ type: "screen" });
  });
  $("mic").addEventListener("click", () => {
    S.voiceOn = !S.voiceOn;
    $("mic").classList.toggle("on", S.voiceOn);
    post({ type: S.voiceOn ? "voice_start" : "voice_stop" });
    input.focus();
  });
  $("new-chat").addEventListener("click", () => newChat(null));
  $("new-project").addEventListener("click", () => projectSheet(null));
  $("open-settings").addEventListener("click", () => post({ type: "open_settings" }));
  $("close").addEventListener("click", () => post({ type: "hide" }));
  $("win-minimize").addEventListener("click", () => post({ type: "minimize_window" }));
  $("win-maximize").addEventListener("click", () => post({ type: "maximize_window" }));
  $("backdrop").addEventListener("mousedown", () => post({ type: "hide" }));
  $("open-window").addEventListener("click", () => post({ type: "open_window" }));
  $("expand").addEventListener("click", () => { setMini(false); $("input").focus(); });
  $("image-mode").addEventListener("click", () => { setImageMode(!S.imageMode); $("input").focus(); });
  $("sel-close").addEventListener("click", () => { hideSelection(); $("input").focus(); });
  for (const b of document.querySelectorAll(".sel-actions button"))
    b.addEventListener("click", () => { const t = S.sel; hideSelection(); openQuick(b.dataset.action, t); post({ type: "quick", action: b.dataset.action, text: t }); });
  $("quick-close").addEventListener("click", () => { closeQuick(); $("input").focus(); });
  $("quick-copy").addEventListener("click", () => { if (S.quick) { post({ type: "copy", text: S.quick.answer }); toast("Copied"); } });
  $("quick-chat").addEventListener("click", () => { post({ type: "quick_to_chat" }); closeQuick(); setMini(false); });
  new ResizeObserver(measureMini).observe($("composer-wrap"));
  new ResizeObserver(measureMini).observe($("extras"));
  const header = $("header");
  header.addEventListener("mousedown", (ev) => {
    if (S.mode === "app" && ev.button === 0 && ev.detail === 1 && !ev.target.closest("button, select, input, a")) post({ type: "move_window" });
  });
  header.addEventListener("dblclick", (ev) => {
    if (S.mode === "app" && !ev.target.closest("button, select, input, a")) post({ type: "maximize_window" });
  });
  new ResizeObserver(sendPanelRect).observe($("panel"));
  $("panel").addEventListener("transitionend", sendPanelRect);
  window.addEventListener("resize", sendPanelRect);
  $("scroller").addEventListener("scroll", () => { $("to-bottom").hidden = nearBottom(); }, { passive: true });
  $("to-bottom").addEventListener("click", () => { $("scroller").scrollTo({ top: $("scroller").scrollHeight, behavior: "smooth" }); });
  for (const b of document.querySelectorAll("#suggestions button")) {
    b.addEventListener("click", () => {
      const input = $("input");
      if (b.dataset.screen === "1") $("attach-screen").click();
      input.value = b.dataset.prompt;
      autosize();
      input.focus();
      input.setSelectionRange(input.value.length, input.value.length);
      if (b.dataset.send === "1") send();
    });
  }
  $("toggle-sidebar").addEventListener("click", () => document.body.classList.toggle("no-sidebar"));
  $("model").addEventListener("change", (ev) => {
    const v = ev.target.value;
    if (v === "\u0002fetch") {
      const cur = selection();
      if (cur) { post({ type: "fetch_models", provider: cur.provider.id }); toast("Fetching models from " + cur.provider.name + "…"); }
      renderModels();
      return;
    }
    const [provider, model] = v.split("\u0001");
    if (S.conv) { S.conv.provider = provider; S.conv.model = model; }
    S.providers.current = provider;
    post({ type: "set_model", conv: S.conv ? S.conv.id : "", provider, model });
    renderSetup();
  });

  let searchTimer = 0;
  $("search").addEventListener("input", () => {
    clearTimeout(searchTimer);
    const q = $("search").value.trim();
    if (!q) { S.search = null; renderSidebar(); return; }
    searchTimer = setTimeout(() => post({ type: "search", query: q }), 160);
  });
  $("search").addEventListener("keydown", (ev) => {
    if (ev.key === "Escape" && $("search").value) { ev.stopPropagation(); $("search").value = ""; S.search = null; renderSidebar(); input.focus(); }
    if (ev.key === "Enter") { const first = document.querySelector("#lists .item[data-conv]"); if (first) openChat(first.dataset.conv); input.focus(); }
  });

  // Links open in the person's browser; code blocks copy.
  $("scroller").addEventListener("click", (ev) => {
    const a = ev.target.closest("a[href]");
    if (a) { ev.preventDefault(); post({ type: "open_url", url: a.getAttribute("href") }); return; }
    const c = ev.target.closest("[data-copy]");
    if (c) {
      const code = c.closest(".code").querySelector("pre").innerText;
      post({ type: "copy", text: code });
      c.textContent = "Copied";
      setTimeout(() => { c.textContent = "Copy"; }, 1400);
    }
  });

  // Project sheet
  $("project-pick").addEventListener("click", () => post({ type: "pick_folder" }));
  $("project-cancel").addEventListener("click", closeSheet);
  $("project-delete").addEventListener("click", () => {
    if (!$("project-delete").dataset.armed) { $("project-delete").dataset.armed = "1"; $("project-delete").textContent = "Click again to delete"; return; }
    delete $("project-delete").dataset.armed;
    $("project-delete").textContent = "Delete project";
    post({ type: "project_delete", id: S.editingProject });
    closeSheet();
  });
  $("project-sheet").addEventListener("submit", (ev) => {
    ev.preventDefault();
    const name = $("project-name").value.trim();
    if (!name) return;
    post({ type: "project_save", id: S.editingProject || "", name, folder: $("project-folder").value,
           instructions: $("project-instructions").value });
  });
  $("sheet-layer").addEventListener("mousedown", (ev) => { if (ev.target === $("sheet-layer")) closeSheet(); });

  // VM panel
  $("vm-button").addEventListener("click", () => toggleVm(!S.vmOpen));
  $("vm-start").addEventListener("click", () => post({ type: "vm_start" }));
  $("vm-stop").addEventListener("click", () => post({ type: "vm_stop" }));
  $("vm-viewer").addEventListener("click", () => post({ type: "vm_viewer" }));
  $("vm-frame").addEventListener("mousedown", (ev) => {
    ev.preventDefault();
    $("vm-screen").focus();
    const p = vmPoint(ev);
    if (p) post({ type: "vm_input", action: "desktop.click", x: p.x, y: p.y, button: ev.button === 2 ? 3 : ev.button === 1 ? 2 : 1 });
  });
  $("vm-frame").addEventListener("contextmenu", (ev) => ev.preventDefault());
  let wheelAt = 0;
  $("vm-screen").addEventListener("wheel", (ev) => {
    ev.preventDefault();
    const now = Date.now();
    if (now - wheelAt < 90) return;
    wheelAt = now;
    const p = vmPoint(ev);
    if (p) post({ type: "vm_input", action: "desktop.move", x: p.x, y: p.y });
    const dir = Math.abs(ev.deltaX) > Math.abs(ev.deltaY) ? (ev.deltaX > 0 ? "right" : "left") : (ev.deltaY > 0 ? "down" : "up");
    post({ type: "vm_input", action: "desktop.scroll", direction: dir, count: Math.min(5, Math.max(1, Math.round(Math.abs(ev.deltaY || ev.deltaX) / 60))) });
  }, { passive: false });
  $("vm-screen").addEventListener("keydown", vmKey);
  $("vm-screen").addEventListener("focus", () => { $("vm-hint").textContent = "Your keys go to the agent's computer. Esc gives them back."; });
  $("vm-screen").addEventListener("blur", () => { $("vm-hint").textContent = "Click into the screen to use it yourself."; });

  // Global keys
  document.addEventListener("keydown", (ev) => {
    if (ev.defaultPrevented) return;
    if (ev.key === "Escape") {
      if (!$("menu").hidden) { closeMenu(); return; }
      if (!$("sheet-layer").hidden) { closeSheet(); return; }
      if (S.mode !== "app") post({ type: "hide" });
      return;
    }
    const mod = ev.ctrlKey || ev.metaKey;
    if (mod && ev.key.toLowerCase() === "n") { ev.preventDefault(); newChat(ev.shiftKey ? null : (S.conv ? S.conv.project : S.draftProject)); }
    else if (mod && ev.key.toLowerCase() === "k") { ev.preventDefault(); $("search").focus(); }
    else if (mod && ev.key === "\\") { ev.preventDefault(); document.body.classList.toggle("no-sidebar"); }
    else if (mod && ev.shiftKey && ev.key.toLowerCase() === "s") { ev.preventDefault(); $("attach-screen").click(); }
    else if (mod && ev.key === ".") { ev.preventDefault(); if (S.conv) post({ type: "stop", conv: S.conv.id }); }
    else if (!mod && !ev.altKey && ev.key.length === 1 && ev.key !== " " && typingGoesToInput(document.activeElement)) input.focus();
  });
  document.addEventListener("mousedown", (ev) => { if (!$("menu").hidden && !ev.target.closest("#menu")) closeMenu(); });

  renderThread();
  renderVm();
  post({ type: "ready" });
}

/* Markdown reduced to its words, for one-line previews. */
function plainText(md) {
  return (md || "").replace(/```[\s\S]*?```/g, " ").replace(/`([^`]*)`/g, "$1").replace(/!?\[([^\]]*)\]\([^)]*\)/g, "$1")
    .replace(/^\s{0,3}(#{1,6}|>|[-*+]|\d+\.)\s+/gm, "").replace(/(\*\*|__|\*|_|~~)(\S[^]*?\S|\S)\1/g, "$2")
    .replace(/^\s*\|?[-:| ]+\|?\s*$/gm, " ").replace(/\|/g, " ").replace(/\s+/g, " ").trim();
}

/* Typing while a button or nothing has the focus goes to the message box, as in Claude's chat. */
function typingGoesToInput(active) {
  if (!active || active === document.body) return true;
  return active.tagName === "BUTTON" && !active.closest("#menu, #sheet-layer, #vm-panel");
}

document.addEventListener("DOMContentLoaded", wire);
