// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 littlejackal
// Tells watch-sites, in this container only, the names of the sites that are open. A page's own address
// goes out before Chromium asks for the page, so that encryption is on before there is anything to see.
let port = null;
const coming = new Map();  // tab: sites that it is loading, redirects included

function site(address) {
  try {
    const url = new URL((address || "").replace(/^(view-source|blob):/, ""));
    return /^https?:$/.test(url.protocol) ? url.hostname.toLowerCase().replace(/\.$/, "") : "";
  } catch { return ""; }
}
function send(message) {
  if (!port) {
    port = chrome.runtime.connectNative("bttf.sites");
    port.onDisconnect.addListener(() => { port = null; setTimeout(report, 1000); });
  }
  port.postMessage(message);
}
// Every open tab, not only the one in front: changing to another tab shows it at once.
async function report() {
  const tabs = await chrome.tabs.query({}), open = new Set();
  let front = "";
  for (const t of tabs) {
    if (t.active) front = site(t.url);
    open.add(site(t.url)).add(site(t.pendingUrl));
  }
  for (const sites of coming.values()) for (const s of sites) open.add(s);
  open.delete("");
  send({front, open: [...open]});
}
chrome.webRequest.onBeforeRequest.addListener(d => {
  const s = site(d.url);
  if (!s) return;
  send({coming: s});
  coming.set(d.tabId, (coming.get(d.tabId) || new Set()).add(s));
}, {urls: ["<all_urls>"], types: ["main_frame"]});
function arrived(d) {
  if (d.frameId !== 0) return;
  if (d.url && site(d.url)) send({coming: site(d.url)});
  coming.delete(d.tabId);
  report();
}
// Not every page is asked for: one can come from memory with the Back button.
chrome.webNavigation.onBeforeNavigate.addListener(d => {
  if (d.frameId === 0 && site(d.url)) send({coming: site(d.url)});
});
chrome.webNavigation.onCommitted.addListener(arrived);
chrome.webNavigation.onErrorOccurred.addListener(arrived);
chrome.tabs.onUpdated.addListener(report);
chrome.tabs.onActivated.addListener(report);
chrome.tabs.onCreated.addListener(report);
chrome.tabs.onReplaced.addListener(report);
chrome.tabs.onRemoved.addListener(id => { coming.delete(id); report(); });
chrome.runtime.onStartup.addListener(report);
report();
