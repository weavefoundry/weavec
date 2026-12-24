// Small corrections to the HTML that Markdown turns into. The styles for where
// code may break are in src/styles/prose.css.
const wordBreak = { type: 'element', tagName: 'wbr', properties: {}, children: [] };

export function tidyHtml() {
  return {
    name: 'tidy-html',
    element: [
      {
        // A heading cell with nothing in it is no heading.
        filter: ['th'],
        visit(node, context) {
          if (node.children.length === 0)
            context.replaceNode(node, { ...node, type: 'element', tagName: 'td', children: [] });
        },
      },
      {
        // A note is part of the text. As a landmark it would need a name of
        // its own, and pages have several notes with one title.
        filter: ['aside'],
        visit(node, context) {
          context.setProperty(node, 'role', 'note');
        },
      },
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
