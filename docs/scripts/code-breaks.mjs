// Where code in the text may break. The styles are in src/styles/prose.css.
const wordBreak = { type: 'element', tagName: 'wbr', properties: {}, children: [] };

export function codeBreaks() {
  return {
    name: 'code-breaks',
    element: [
      {
        // Short code with a hyphen moves to the next line whole.
        filter: ['code'],
        visit(node, context) {
          const [text] = node.children;
          if (text?.type === 'text' && text.value.includes('-') && text.value.length <= 26)
            context.setProperty(node, 'className', 'whole');
        },
      },
      {
        // A path in a table's narrow column breaks after a slash, and not
        // inside a name.
        filter: ['table'],
        visit(table, context) {
          const visit = (node) => {
            if (node.tagName !== 'code') return (node.children ?? []).forEach(visit);
            for (const text of node.children)
              if (text.type === 'text' && text.value.includes('/'))
                context.replaceNode(
                  text,
                  text.value
                    .split(/(?<=\/)(?=.)/)
                    .flatMap((value, index) => [
                      ...(index ? [wordBreak] : []),
                      { type: 'text', value },
                    ]),
                );
          };
          visit(table);
        },
      },
    ],
  };
}
