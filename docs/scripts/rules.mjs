// How the rules reference is grouped: one entry per `##` section of
// resources/safe/rules.md, which stays the text of record (the compiler embeds
// it for --weavec-explain). The build fails when a section has no entry here.
const rule = (name, languages, summary) => ({ name, languages, summary });

export const ruleGroups = [
  {
    label: 'Bounds and strings',
    rules: [
      rule('index-single', 'C, C++', 'Index a pointer only where its element type is known.'),
      rule('call-args', 'C, C++', 'An argument’s bound covers what the parameter declares.'),
      rule('counted-pair', 'C, C++', 'A pointer and its count change together.'),
      rule('field-address', 'C, C++', 'The address of a pointer field stays in the function.'),
      rule('string-index', 'C, C++', 'A string is read at its current byte and stepped forward.'),
      rule('string-write', 'C, C++', 'A null-terminated string is read-only.'),
    ],
  },
  {
    label: 'Types and conversions',
    rules: [
      rule('pointer-cast', 'C, C++', 'No conversion forges a pointer; the rest are checked.'),
      rule('pointer-bytes', 'C, C++', 'Memory that holds pointers is not written as bytes.'),
      rule('int-to-pointer', 'C, C++', 'No integer becomes a pointer.'),
      rule('union-pointer', 'C, C++', 'A union that holds a pointer says its tag.'),
    ],
  },
  {
    label: 'Ownership and borrows',
    rules: [
      rule('owner-moved', 'C, C++', 'An owner is not used after it was moved or released.'),
      rule('owner-leak', 'C', 'An owner holds no block when it is dropped.'),
      rule('owner-source', 'C', 'Only an owner’s value goes into an owner.'),
      rule('owner-path', 'C, C++', 'An owner changes only along the path that owns it.'),
      rule('owner-slot', 'C', 'An element or field moved out of is assigned at once.'),
      rule('raw-owner', 'C++', 'Objects own memory: no raw new, delete or free.'),
      rule('stale-borrow', 'C, C++', 'A borrow is not used after its owner changed.'),
      rule('call-alias', 'C, C++', 'Two arguments of a call do not reach the same owner.'),
      rule('escape', 'C, C++', 'A borrow does not outlive what it points into.'),
    ],
  },
  {
    label: 'Threads',
    rules: [
      rule('thread-send', 'C++', 'What a thread is given by value is sendable.'),
      rule('thread-share', 'C++', 'What a thread reaches by reference is shareable.'),
      rule('thread-lent', 'C++', 'A local lent to a thread is left alone until it ends.'),
      rule('lock-held', 'C++', 'A locked member is used only while its lock is held.'),
    ],
  },
  {
    label: 'Defined behavior',
    rules: [
      rule('assumed', 'C, C++', 'Nothing unchecked is asserted to the optimizer.'),
      rule('variadic', 'C, C++', 'No variadic arguments are read.'),
      rule('no-asm', 'C, C++', 'No inline assembly, setjmp or computed goto.'),
      rule('signal-handler', 'C, C++', 'No code is registered to run between instructions.'),
      rule('not-modeled', 'C, C++', 'What the rules do not follow is rejected.'),
      rule('defined', 'C, C++', 'What every remaining operation does.'),
    ],
  },
  {
    label: 'Boundaries',
    rules: [
      rule('unsafe-block', 'C, C++', 'A safe function holds no unsafe block.'),
      rule('bad-annotation', 'C, C++', 'An annotation names something that can be a bound.'),
      rule('definition-mismatch', 'C, C++', 'Safe units agree on the types they share.'),
      rule('foreign-call', 'C, C++', 'Code WeaveC did not compile is called by a contract.'),
    ],
  },
  {
    label: 'Background',
    rules: [
      rule('safe-cxx', 'C++', 'Owners, borrows, views and references: what the rules are about.'),
      rule('fix', 'C, C++', 'What an error’s fix is, and how to apply them all.'),
    ],
  },
];

export const ruleNames = ruleGroups.flatMap((group) => group.rules.map((entry) => entry.name));
