// SPDX-License-Identifier: GPL-2.0-or-later
// Copyright (C) 2026 littlejackal
// With these, a page would think that the user cancels each time. Without them it uses an ordinary download.
for (const name of ["showOpenFilePicker", "showSaveFilePicker", "showDirectoryPicker"]) {
  delete window[name];
  delete Window.prototype[name];
}
