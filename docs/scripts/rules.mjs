// How the rules reference is grouped: one entry per `##` section of
// resources/safe/rules.md, which stays the text of record (the compiler embeds
// it for weavec explain). The build fails when a section has no entry here.
const rule = (name, languages, summary) => ({ name, languages, summary });

export const ruleGroups = [
  {
    label: 'Bounds and strings',
    rules: [
      rule(
        'index-single',
        'C, C++',
        'Index a pointer only when the compiler knows what it points to.',
      ),
      rule('index-bound', 'C, C++', 'An index stays below the bound that is declared.'),
      rule('iterator-end', 'C++', 'Compare an iterator with the end before you read through it.'),
      rule('call-args', 'C, C++', 'An argument reaches as far as the parameter says it does.'),
      rule('counted-pair', 'C, C++', 'A pointer and its count change together.'),
      rule('field-address', 'C, C++', 'The address of a pointer field stays in the function.'),
      rule('string-index', 'C, C++', 'Read a string from its start, or get its length first.'),
      rule(
        'string-write',
        'C, C++',
        'A string is read-only. If you write to a buffer, declare its count.',
      ),
    ],
  },
  {
    label: 'Types and conversions',
    rules: [
      rule('pointer-cast', 'C, C++', 'A pointer converts only where the new type can be checked.'),
      rule('pointer-bytes', 'C, C++', 'Memory that holds pointers is not written as bytes.'),
      rule('int-to-pointer', 'C, C++', 'An integer does not become a pointer.'),
      rule('union-pointer', 'C, C++', 'A union that holds a pointer says which member is stored.'),
    ],
  },
  {
    label: 'Ownership and borrows',
    rules: [
      rule('owner-moved', 'C, C++', 'Nothing uses a block after it was freed or given away.'),
      rule('owner-leak', 'C', 'Free a block, or give it away, before its owner goes away.'),
      rule('owner-source', 'C', 'Only a pointer that owns a block goes into an owner.'),
      rule('owner-count', 'C', 'Count one share of a block for each of its owners.'),
      rule('owner-path', 'C, C++', 'What an object owns is changed only through its owner.'),
      rule('owner-slot', 'C', 'After you free an element, assign it at once.'),
      rule('raw-owner', 'C++', 'Objects own memory. No raw new, delete or free.'),
      rule(
        'stale-borrow',
        'C, C++',
        'Do not use a pointer into something after that thing has changed.',
      ),
      rule('call-alias', 'C, C++', 'Do not pass an object and a pointer into it to the same call.'),
      rule('escape', 'C, C++', 'A pointer to a local, or a borrowed one, is not kept.'),
    ],
  },
  {
    label: 'Threads',
    rules: [
      rule('thread-send', 'C++', 'What a thread gets by value is its own.'),
      rule('thread-share', 'C++', 'What several threads can reach is locked, atomic or constant.'),
      rule('thread-lent', 'C++', 'While a thread borrows a local, leave the local alone.'),
      rule('lock-held', 'C++', 'Take the lock before you use what it guards.'),
    ],
  },
  {
    label: 'Defined behavior',
    rules: [
      rule('assumed', 'C, C++', 'Make no promises to the optimizer that nobody checks.'),
      rule('variadic', 'C, C++', 'Do not read variadic arguments.'),
      rule('no-asm', 'C, C++', 'No inline assembly, setjmp or computed goto.'),
      rule('signal-handler', 'C, C++', 'Register signal handlers outside safe code.'),
      rule(
        'not-modeled',
        'C, C++',
        'Constructs that the rules do not follow, such as goto in C++.',
      ),
      rule('defined', 'C, C++', 'What overflow, division by zero and the like do in safe code.'),
    ],
  },
  {
    label: 'Boundaries',
    rules: [
      rule('unsafe-block', 'C, C++', 'A safe function contains no unsafe block.'),
      rule('bad-annotation', 'C, C++', 'An annotation makes sense where it is.'),
      rule('exempt', 'C, C++', 'What the rules do not cover is listed.'),
      rule('definition-mismatch', 'C, C++', 'Safe files agree on the types they share.'),
      rule('foreign-call', 'C, C++', 'Call a library that WeaveC did not compile by a contract.'),
    ],
  },
  {
    label: 'Background',
    rules: [
      rule('safe-cxx', 'C++', 'Owners, borrows and views: the words the C++ rules use.'),
      rule('fix', 'C, C++', 'What the fix in an error means, and how to apply them all.'),
    ],
  },
];

export const ruleNames = ruleGroups.flatMap((group) => group.rules.map((entry) => entry.name));

/** What a rule does in a release that is older than the text of its page. */
export const newerRules = {
  'index-single':
    'Version %VERSION% does not find bounds. There, a pointer that declares none points to one object, and an index through it is an error.',
  'call-args':
    'Version %VERSION% does not find bounds. There, a pointer that declares none points to one object, and an index through it is an error. The same is true of a call that reads more than one.',
  escape:
    'Contracts, and the `WEAVEC_FOREIGN` in some of these examples, come with the next version.',
  variadic:
    'Version %VERSION% also rejects a call of a variadic function that the file only declares.',
  'bad-annotation':
    'Contracts, and the `WEAVEC_FOREIGN` in some of these examples, come with the next version.',
  exempt: '`weavec check` comes with the next version.',
  'foreign-call':
    'This rule comes with the next version. Version %VERSION% lets safe code call any library, and trusts it with every pointer it is given.',
};
