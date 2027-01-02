import test from 'node:test';
import assert from 'node:assert/strict';
import {
  describe,
  highlightSessions,
  newer,
  rewriteMarkdown,
  rewriteUrl,
  rfcStatus,
  sections,
} from './content.mjs';
import { summaryOnly } from './search-scope.mjs';

const routes = {
  'docs/architecture.md': '/internals/architecture/',
  'docs/architecture.md#the-runtime': '/internals/the-runtime/',
  'docs/rfcs/0030-prove-or-trap.md': '/rfcs/0030-prove-or-trap/',
};
test('cross-file anchors follow split sections', () => {
  assert.equal(
    rewriteUrl('../architecture.md#the-runtime', 'docs/rfcs/README.md', routes),
    '/internals/the-runtime/',
  );
  assert.equal(
    rewriteUrl('#the-runtime', 'docs/architecture.md', routes),
    '/internals/the-runtime/',
  );
  assert.equal(
    rewriteUrl('0030-prove-or-trap.md#soundness', 'docs/rfcs/0018-checked.md', routes),
    '/rfcs/0030-prove-or-trap/#soundness',
  );
});
test('code examples and external URLs are unchanged; reference links are rewritten', () => {
  const markdown =
    '[guide][g]\n\n[g]: architecture.md#the-runtime\n\n`[code](architecture.md)`\n\n```md\n[code](architecture.md)\n```\n\n[external](https://example.com/)';
  const result = rewriteMarkdown(markdown, 'docs/roadmap.md', routes);
  assert.ok(result.includes('[g]: /internals/the-runtime/\n'));
  assert.ok(result.includes('`[code](architecture.md)`'));
  assert.ok(result.includes('```md\n[code](architecture.md)\n```'));
  assert.ok(result.includes('[external](https://example.com/)'));
});
test('repository files link to their source and cannot escape the repository', () => {
  assert.equal(
    rewriteUrl('../runtime/weavec_rt.h', 'docs/architecture.md', routes),
    'https://github.com/weavefoundry/weavec/blob/main/runtime/weavec_rt.h',
  );
  assert.throws(() => rewriteUrl('../../private.txt', 'docs/file.md', routes), /leaves repository/);
});
test('section splitting ignores headings inside code fences', () => {
  const result = sections('# Guide\n\n## First\n\n```md\n## Example\n```\n\n## Second\ntext');
  assert.deepEqual(
    result.map((part) => part.title),
    ['First', 'Second'],
  );
  assert.ok(result[0].body.includes('## Example'));
});
test('an RFC status comes from its header block', () => {
  const superseded =
    '# RFC 0018: Title\n\n- **Status**: Superseded\n- **Supersedes / superseded by**: Superseded by RFC 0030\n\n> Superseded by [RFC 0030](0030-prove-or-trap.md).\n\nLater text names **Status**: Implemented.';
  assert.equal(rfcStatus(superseded), 'Superseded');
  assert.equal(rfcStatus('# RFC 0030: Title\n\n- **Status**: Accepted  \n'), 'Accepted');
  assert.equal(rfcStatus('# RFC 0099: No header\n'), 'Draft');
});
test('terminal output fenced as text is highlighted as a session', () => {
  const report = '```text\nweavec: double-free at f.c:3:40: free of 0x10\n```';
  assert.equal(highlightSessions(report), report.replace('```text', '```session'));
  const layout = '```text\nshadow = address >> 4\n```\n\n```sh\n$ make\n```';
  assert.equal(highlightSessions(layout), layout);
});
test('a description is the first paragraph as plain text, cut at a sentence', () => {
  assert.equal(
    describe('## Title\n\nA `call` that [frees](x) a block.'),
    'A call that frees a block.',
  );
  const long = `${'A sentence that is long enough to stand alone as one. '.repeat(2)}${'more '.repeat(40)}`;
  assert.equal(
    describe(long),
    'A sentence that is long enough to stand alone as one. '.repeat(2).trim(),
  );
  assert.ok(describe('word '.repeat(60)).endsWith('…'));
});
test('search reads an RFC up to the end of its summary', () => {
  const heading = (id) =>
    `<div class="sl-heading-wrapper level-h2"><h2 id="${id}">${id}</h2></div>`;
  const html = summaryOnly(
    `<div class="sl-markdown-content"><p>Status</p>${heading('summary')}<p>kept</p>` +
      `${heading('motivation')}<p>left out</p></div>`,
  );
  assert.match(html, /<p>Status<\/p>/);
  assert.match(html, /<p>kept<\/p>/);
  assert.match(html, /<p data-pagefind-ignore="">left out<\/p>/);
});
test('what is newer than the release says so until it is released', () => {
  const markdown =
    'Text.\n\n<!-- since 0.26.0 -->\n\nIt was an error.\n\n<!-- /since -->\n\nMore.\n\n' +
    '| `X`<!-- since 0.26.0 --> (new)<!-- /since --> | y |\n';
  assert.equal(
    newer(markdown, '0.25.0'),
    'Text.\n\n:::note[Newer than version 0.25.0]\nIt was an error.\n:::\n\nMore.\n\n| `X` (new) | y |\n',
  );
  assert.equal(newer(markdown, '0.26.0'), 'Text.\n\nMore.\n\n| `X` | y |\n');
  assert.equal(newer(markdown, '1.0.0'), newer(markdown, '0.26.0'));
  const example = '```md\n<!-- since 0.26.0 -->\nText\n<!-- /since -->\n```\n';
  assert.equal(newer(example, '0.25.0'), example);
});
test('a note of what is newer holds nothing that must stay after the release', () => {
  const tagged = (body) => `<!-- since 0.26.0 -->\n\n${body}\n\n<!-- /since -->\n`;
  for (const body of ['### New\n\nText.', '| a | b |\n| - | - |', '```c\nint x;\n```'])
    assert.throws(() => newer(tagged(body), '0.25.0'), /Not a note/);
  assert.throws(() => newer('Text.\n\n<!-- since 0.26.0 -->\n', '0.25.0'), /Not a note/);
  assert.throws(() => newer('Text.\n\n<!-- /since -->\n', '0.25.0'), /Not a note/);
});
