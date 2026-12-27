// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 littlejackal
// Connects Chromium's downloads with send-files, in this container only. See there for the messages.
// The SGI lists the downloads in a window of its own, so Chromium shows no button for them and keeps no list.
const folder = "/dev/shm/bttf-downloads/";
let port = null, hold = false, shown = null;
const still = new Map();  // downloads that make no progress: how much they have, and since when
const ours = new Set();  // downloads that we paused, and not the user

function connect() {
  port = chrome.runtime.connectNative("bttf.downloads");
  port.onDisconnect.addListener(() => { port = null; setTimeout(connect, 1000); });
  port.onMessage.addListener(hear);
  report({});
}
async function hear(message) {
  if (message.cancel) {
    for (const d of await chrome.downloads.search({state: "in_progress"})) chrome.downloads.cancel(d.id).catch(() => {});
    ours.clear();
  }
  hold = message.hold === true;
  if (hold) {
    for (const d of await chrome.downloads.search({state: "in_progress"})) await pause(d);
  } else {
    for (const id of ours) chrome.downloads.resume(id).catch(() => {});
    ours.clear();
  }
}
async function pause(d) {
  if (d.paused) return;
  ours.add(d.id);
  await chrome.downloads.pause(d.id).catch(() => ours.delete(d.id));
  if (!hold && ours.delete(d.id)) chrome.downloads.resume(d.id).catch(() => {});
}
async function report(query) {
  for (const d of await chrome.downloads.search({...query, orderBy: ["-startTime"], limit: 20}))
    if (port) port.postMessage({id: d.id, name: d.filename.replace(/^.*\//, ""), state: d.state,
      have: d.bytesReceived, total: Math.max(d.totalBytes, d.fileSize, 0)});
}
chrome.downloads.onCreated.addListener(d => { if (hold) pause(d); report({id: d.id}); });
chrome.downloads.onChanged.addListener(async d => {
  await report({id: d.id});  // first: send-files waits to hear that it is complete
  if (d.state && d.state.current === "complete") forget({id: d.id});
  // Chromium may go on by itself after a short break.
  if (d.state && d.state.current === "interrupted") setTimeout(forget, 30000, {id: d.id, state: "interrupted"});
});
// Only the entry goes, not a finished file. What is left of an unfinished one goes too.
async function forget(query) {
  for (const d of await chrome.downloads.search(query))
    if (d.state !== "in_progress" && d.filename.startsWith(folder)) chrome.downloads.erase({id: d.id}).catch(() => {});
}
// Chromium may hold a download back until the user confirms it, and doesn't say so here. Then the button has to be there.
async function watch() {
  const running = await chrome.downloads.search({state: "in_progress"}), now = Date.now();
  for (const id of still.keys()) if (!running.some(d => d.id === id)) still.delete(id);
  let stuck = false;
  for (const d of running) {
    const old = still.get(d.id);
    if (!old || d.paused || old.have !== d.bytesReceived) still.set(d.id, {have: d.bytesReceived, since: now});
    else stuck ||= now - old.since > 4000;
  }
  if (stuck !== shown) {
    shown = stuck;
    chrome.downloads.setUiOptions({enabled: stuck}).catch(() => { shown = null; });
  }
}
watch();
setInterval(watch, 1000);
setTimeout(forget, 2000, {});  // what an earlier browser left. Chromium reads its list only after the start
chrome.runtime.onStartup.addListener(() => {});
connect();
