// A TextMate grammar for terminal sessions: prompts and commands, Clang's
// diagnostics, Safe C's rule errors and WeaveC's run-time reports. What a
// diagnostic starts with is a place in a file, or a program or an object, or
// nothing.
const diagnostic = (level, scope) => ({
  match: `^(?:(\\S+?:\\d+(?::\\d+)?:|(?!weavec:)\\S+:) )?(${level}:)(.*?)(\\[[\\w=:-]+\\])?$`,
  captures: {
    1: { name: 'comment.location.session' },
    2: { name: scope },
    3: { name: 'string.message.session' },
    4: { name: 'entity.name.rule.session' },
  },
});

export const session = {
  name: 'session',
  scopeName: 'source.session',
  patterns: [
    {
      match: '^(\\$|>) (.*)$',
      captures: {
        1: { name: 'punctuation.prompt.session' },
        2: { patterns: [{ include: '#command' }] },
      },
    },
    diagnostic('(?:fatal )?error', 'invalid.error.session'),
    diagnostic('warning', 'keyword.warning.session'),
    diagnostic('(?:note|remark)', 'support.note.session'),
    {
      match: '^(weavec: summary:) ([a-z-]+) (at \\S+)(.*)$',
      captures: {
        1: { name: 'comment.prefix.session' },
        2: { name: 'invalid.kind.session' },
        3: { name: 'comment.location.session' },
        4: { name: 'comment.session' },
      },
    },
    {
      match: '^(weavec:) ([a-z]+(?:-[a-z]+)+) (at) (\\S+?:\\d+(?::\\d+)?)(:)(.*)$',
      captures: {
        1: { name: 'comment.prefix.session' },
        2: { name: 'invalid.kind.session' },
        3: { name: 'comment.session' },
        4: { name: 'constant.location.session' },
        5: { name: 'comment.session' },
        6: { name: 'string.message.session' },
      },
    },
    {
      match: '^(weavec: [a-z-]+:)(.*)$',
      captures: { 1: { name: 'comment.prefix.session' } },
    },
    { match: '^weavec:', name: 'comment.prefix.session' },
    {
      match: '^\\s+(#\\d+) (0x[0-9a-f]+) (in) (\\S+) (.*)$',
      captures: {
        1: { name: 'comment.frame.session' },
        2: { name: 'comment.address.session' },
        3: { name: 'comment.session' },
        4: { name: 'entity.name.function.session' },
        5: { name: 'constant.location.session' },
      },
    },
    { match: '^\\s*\\d* \\|', name: 'comment.gutter.session' },
  ],
  repository: {
    command: {
      patterns: [
        { match: '\\s#.*$', name: 'comment.session' },
        { match: '"[^"]*"|\'[^\']*\'', name: 'string.session' },
        { match: '\\b[A-Z][A-Z0-9_]+(?==)', name: 'variable.session' },
        { match: '(?<=\\s)--?[\\w-]+', name: 'keyword.option.session' },
        { match: '\\bweavec-c(?:c|\\+\\+)', name: 'entity.name.function.session' },
      ],
    },
  },
};
