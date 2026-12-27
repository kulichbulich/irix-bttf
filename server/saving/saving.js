// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 littlejackal
// policies.json turns off every file dialog, because they show the server's files. Chromium's "Save link as" and its
// like are grey then. These entries of the right-click menu save in the Downloads folder without asking.
const entries = [
  ["link", "Save Link to Downloads", c => c.linkUrl],
  ["image", "Save Image to Downloads", c => c.srcUrl],
  ["video", "Save Video to Downloads", c => c.srcUrl],
  ["audio", "Save Sound to Downloads", c => c.srcUrl],
  ["page", "Save Page to Downloads", c => c.pageUrl],
  ["frame", "Save Page to Downloads", c => /^https?:/i.test(c.frameUrl) ? c.frameUrl : c.pageUrl],  // also a PDF
];
chrome.contextMenus.removeAll(() => {
  for (const [context, title] of entries)
    chrome.contextMenus.create({id: context, title, contexts: [context]}, () => void chrome.runtime.lastError);
});
chrome.contextMenus.onClicked.addListener(clicked => {
  const url = entries.find(e => e[0] === clicked.menuItemId)[2](clicked);
  if (/^(https?|data|ftp):/i.test(url || "")) chrome.downloads.download({url, saveAs: false}).catch(() => {});
});
