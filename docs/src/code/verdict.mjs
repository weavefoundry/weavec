// Marks a code block's frame `accepted` or `rejected` from the fence's own words
// (```c rejected), which the rules' examples and their checker already use.
import { ruleNames } from '../../scripts/rules.mjs';
import { definePlugin } from '@astrojs/starlight/expressive-code';
import { addClassName } from '@astrojs/starlight/expressive-code/hast';

export const verdict = () =>
  definePlugin({
    name: 'Verdict',
    hooks: {
      preprocessMetadata: ({ codeBlock }) => {
        const words = codeBlock.meta.split(/\s+/);
        const kind = ['accepted', 'rejected'].find((word) => words.includes(word));
        if (!kind) return;
        codeBlock.props.verdict = kind;
        const rule = words.find((word) => ruleNames.includes(word));
        const declared = words.includes('declared') ? ' under -fweavec-safe-bounds=declared' : '';
        codeBlock.props.title ??=
          kind === 'accepted' ? 'Accepted' : `Rejected${rule ? ` by ${rule}` : ''}${declared}`;
      },
      postprocessRenderedBlock: ({ codeBlock, renderData }) => {
        if (codeBlock.props.verdict)
          addClassName(renderData.blockAst, `verdict-${codeBlock.props.verdict}`);
      },
    },
  });
