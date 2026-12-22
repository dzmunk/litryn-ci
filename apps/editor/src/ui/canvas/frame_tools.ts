// The frame mode's tools, one part the canvas fetches when the page first shows its objects
// (overlay.ts): the select tool's handles, the free shapes' and in-text objects' handles, and the
// drawing tools, ready by the time one is chosen.
export { installHandles } from './object_handles';
export { installDrawTool } from './draw_tool';
export { installFreeHandles } from './free_handles';
export { installInTextHandles } from './in_text_handles';
