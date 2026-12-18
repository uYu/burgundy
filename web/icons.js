const paths = {
  bulb: '<path d="M9 18h6m-5 3h4m-5-6c0-3-3-3-3-7a6 6 0 0 1 12 0c0 4-3 4-3 7Z"/>',
  undo: '<path d="M9 5 3 11l6 6M3 11h12a6 6 0 0 1 6 6v2"/>',
  castle:
    '<path d="M3 21h18M5 21V9H3V3h3v3h3V3h3v3h3V3h3v3h3V3h1v6h-3v12M9 21v-5a3 3 0 0 1 6 0v5M6 10h12"/>',
  crown: '<path d="m2 6 5 4 5-7 5 7 5-4-3 12H5L2 6Zm4 15h12"/>',
  take: '<path d="m3 8 9-5 9 5-9 5-9-5Zm0 4 9 5 9-5M3 16l9 5 9-5"/>',
  place: '<path d="m12 2 8 5v9l-8 5-8-5V7l8-5Zm0 6v7m-3.5-3.5h7"/>',
  sell: '<path d="M3 8h18l-2-5H5L3 8Zm1 0v2a2 2 0 0 0 4 0 2 2 0 0 0 4 0 2 2 0 0 0 4 0 2 2 0 0 0 4 0V8M5 13v8h14v-8M9 21v-6h5v6"/>',
  workers:
    '<circle cx="10" cy="7" r="3"/><path d="M3 20v-2a7 7 0 0 1 14 0v2M16 4a3 3 0 0 1 0 6m3 3a5 5 0 0 1 3 5v2"/>',
  silver:
    '<ellipse cx="12" cy="8" rx="8" ry="4"/><path d="M4 8v4c0 5 16 5 16 0V8M4 13v4c0 5 16 5 16 0v-4"/>',
  book: '<path d="M2 4c4-1 7 0 10 2 3-2 6-3 10-2v15c-4-1-7 0-10 2-3-2-6-3-10-2V4Zm10 2v15"/>',
  box: '<path d="m3 7 9-5 9 5-9 5-9-5Zm0 0v10l9 5 9-5V7m-9 5v10M7.5 4.5l9 5"/>',
  ship: '<path d="m3 16 9 3 9-3-3 5H6l-3-5Zm9-2V2l7 10-7 2Zm-3-1H4l5-8v8Z"/>',
  dice: '<rect x="3" y="3" width="18" height="18" rx="4"/><circle cx="8" cy="8" r="1"/><circle cx="16" cy="16" r="1"/><circle cx="12" cy="12" r="1"/>',
  spark:
    '<path d="m12 3 2.1 6.9L21 12l-6.9 2.1L12 21l-2.1-6.9L3 12l6.9-2.1L12 3Z"/>',
  flag: '<path d="M5 22V3c5-4 9 4 15 0v11c-6 4-10-4-15 0"/>',
  scroll:
    '<path d="M5 5a2 2 0 1 1 4 0v12a3 3 0 1 0 3-3h9a3 3 0 0 1-3 6h-6M7 3h11v9M2 7h7M11 7h4m-4 3h4"/>',
  compass:
    '<circle cx="12" cy="12" r="9"/><path d="m15.5 8.5-2 5-5 2 2-5 5-2Z"/>',
  chevron: '<path d="m8 10 4 4 4-4"/>',
  arrow: '<path d="M4 12h16m-5-5 5 5-5 5"/>',
  check: '<path d="m4 12 5 5L20 6"/>',
  close: '<path d="m6 6 12 12M18 6 6 18"/>',
  hour: '<path d="M5 3h14M5 21h14M7 3v3c0 3 3 4 5 6-2 2-5 3-5 6v3m10 0v-3c0-3-3-4-5-6 2-2 5-3 5-6V3"/>',
  history: '<path d="M3 11a9 9 0 1 1 2 7M3 4v7h7m2-5v7l4 2"/>',
  list: '<path d="M8 6h13M8 12h13M8 18h13M3 6h.1M3 12h.1M3 18h.1"/>',
  wheat:
    '<path d="M12 21V5m0 7c-5 0-6-3-6-5 5 0 6 3 6 5Zm0 6c-5 0-6-3-6-5 5 0 6 3 6 5Zm0-8c5 0 6-3 6-5-5 0-6 3-6 5Zm0 6c5 0 6-3 6-5-5 0-6 3-6 5Z"/>',
  mine: '<path d="m2 20 6-11 3 4 4-9 7 16H2Zm11-12 3 4 2-2"/>',
  town: '<path d="m2 10 7-6 7 6M4 9v12h10V9m2-4 5 4v12h-4M8 21v-5h3v5"/>',
}
export const icon = (key, size = 18) =>
  '<svg class="icon" aria-hidden="true" width="' +
  size +
  '" height="' +
  size +
  '" viewBox="0 0 24 24" fill="none" stroke="currentColor" stroke-width="1.65" stroke-linecap="round" stroke-linejoin="round">' +
  (paths[key] || '') +
  '</svg>'
export const crest =
  '<svg width="42" height="48" viewBox="0 0 42 48" aria-hidden="true"><path fill="#712d3d" d="M3 3q18-3 36 0v20c0 11-10 17-18 22C13 40 3 34 3 23Z"/><path fill="none" stroke="#d8b875" stroke-width="1" d="M6 6q15-3 30 0v17c0 8-7 14-15 19C13 37 6 31 6 23Z"/><path fill="#f5ddb0" d="M10 12h4v3h3v-5h3v3h3v-3h3v5h3v-3h3v8h-2v11H12V20h-2Zm9 18h5v-5a2.5 2.5 0 0 0-5 0Z" fill-rule="evenodd"/><path fill="#c4a66a" d="m18 36 3-2 3 2-3 2z"/></svg>'
