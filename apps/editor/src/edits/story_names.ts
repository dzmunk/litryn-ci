// A story a question names (apps/editor/host/session.mjs `storyId`): a declared story's name, or
// an id-less paginate's text `@@paginateN`. A frame's own text has none.
export const storyNamed = (story: string) =>
    /^@@paginate[1-9][0-9]*$/.test(story) ||
    (story.length < 64 && /^[A-Za-z_][A-Za-z0-9_-]*$/.test(story));
