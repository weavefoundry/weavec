// How a session wraps on a narrow screen.
//
// A compiler's message quotes a line of source and puts a caret under it. The
// message may wrap. The two lines below it may not, or the caret would point
// at nothing. And a browser breaks a line after any hyphen, which would leave
// `-` at the end of one line and `c` at the start of the next, so a short word
// with a hyphen in it stays whole.
import { definePlugin } from '@astrojs/starlight/expressive-code';
import { addClassName, h } from '@astrojs/starlight/expressive-code/hast';

const longestWhole = 24;
const hyphenated = new RegExp(`(\\S*-\\S*)`);

const keepWords = (node) => {
  node.children = node.children.flatMap((child) => {
    if (child.type !== 'text') {
      if (child.children) keepWords(child);
      return child;
    }
    if (!child.value.includes('-')) return child;
    return child.value
      .split(hyphenated)
      .filter(Boolean)
      .map((value) =>
        value.includes('-') && value.length <= longestWhole
          ? h('span.whole', value)
          : { type: 'text', value },
      );
  });
};

export const quotedSource = () =>
  definePlugin({
    name: 'Quoted source',
    baseStyles: `
      .wrap .ec-line.quoted .code { white-space: pre; }
      .wrap .ec-line .whole { white-space: nowrap; }
    `,
    hooks: {
      postprocessRenderedLine: ({ codeBlock, line, renderData }) => {
        if (!['console', 'session'].includes(codeBlock.language)) return;
        if (/^\s*\d* \| /.test(line.text)) addClassName(renderData.lineAst, 'quoted');
        else keepWords(renderData.lineAst);
      },
    },
  });
