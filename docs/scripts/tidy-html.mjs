// Small corrections to the HTML that Markdown turns into. The styles for where
// code may break are in src/styles/prose.css.
const label = /^\w+(?:\.\w+){2,}$/;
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
          // A fenced block is a `code` too, and ends with a new line.
          if (text?.type !== 'text' || !/^[^\n]*-[^\n]*$/.test(text.value)) return;
          if (text.value.length <= 26)
            context.setProperty(
              node,
              'className',
              text.value.length <= 16 ? 'whole short' : 'whole',
            );
          // So does each option of a longer command.
          else if (text.value.includes(' '))
            context.replaceNode(
              text,
              text.value
                .split(/(\S*-\S*)/)
                .filter(Boolean)
                .map((value) =>
                  value.includes('-') && value.length <= 26
                    ? {
                        type: 'element',
                        tagName: 'span',
                        properties: { className: ['whole'] },
                        children: [{ type: 'text', value }],
                      }
                    : { type: 'text', value },
                ),
            );
        },
      },
      {
        // A path in a table's narrow column breaks after a slash, and a label
        // of the C++ standard after a dot, and not inside a name.
        filter: ['table'],
        visit(table, context) {
          const visit = (node) => {
            if (node.tagName !== 'code') return (node.children ?? []).forEach(visit);
            for (const text of node.children)
              if (text.type === 'text' && (text.value.includes('/') || label.test(text.value)))
                context.replaceNode(
                  text,
                  text.value
                    .split(text.value.includes('/') ? /(?<=\/)(?=.)/ : /(?<=\.)(?=.)/)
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
