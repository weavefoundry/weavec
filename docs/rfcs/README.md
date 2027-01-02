# WeaveC RFCs

Design changes to what WeaveC guards, how its runtime enforces it and what
it guarantees go through a lightweight RFC. The RFC is the durable record
of *why* the design is the way it is; the code and tests record *what* it
does.

## When an RFC is required

Write an RFC when a change would:

- change which accesses get a guard, or add or change a rule that removes
  one (`lib/Frontend/Guard*.cpp`);
- change the shadow encoding, frame layout, global redzones, the
  quarantine or the sweep;
- change the runtime's checked library wrappers, its report kinds or their
  formats, or the grammar of the library table (`lib/Core/LibrarySpec.txt`;
  a row for one more function needs none);
- change the enforcement ledger's format or the driver's `-fweavec-*` flags;
- add or change an annotation in `resources/include/weavec.h`;
- change what WeaveC guarantees, including trading soundness for cost.

Do **not** write an RFC for driver plumbing, build or CI changes,
documentation, or bug fixes that bring the implementation in line with an
already-accepted RFC. Those go through normal
pull requests; release-worthy changes appear in the generated `CHANGELOG.md`.

## Process

1. Copy [`0000-template.md`](0000-template.md) to `NNNN-short-title.md` using
   the next unused number, fill it in, and open a pull request containing only
   the RFC. Discussion happens on that PR.
2. When there is consensus, the RFC is merged with status **Accepted**.
   Implementation proceeds in follow-up PRs that reference the RFC number.
3. When every item in the RFC's *Detailed design* and *Diagnostics* sections
   has landed with tests, a PR flips the status to **Implemented**. Lit tests
   that pin RFC behavior are named by feature (`test/Guards/<feature>.c`,
   `test/cases/<area>/…`), and the pull request names the RFC.
4. An RFC that is abandoned is marked **Withdrawn**; one replaced by a later
   RFC is marked **Superseded** with a link. RFCs are never deleted or
   renumbered.

Statuses: `Draft` → `Accepted` → `Implemented`, or `Withdrawn` /
`Superseded`.

Small corrections to an Accepted RFC (typos, clarifying a sentence to match
what was actually built) may be made directly. Anything that changes a
decision is a new RFC that supersedes the relevant section.

## Index

| RFC                                      | Title                              | Status   |
| ---------------------------------------- | ---------------------------------- | -------- |
| [0001](0001-ownership-model.md)          | Ownership, borrowing and lifetimes | Superseded |
| [0002](0002-intraprocedural-checking.md) | Sound intra-procedural checking    | Superseded |
| [0003](0003-signature-inference.md)      | Signature inference                | Superseded |
| [0004](0004-unsafe-boundaries.md)        | Unsafe boundaries: raw pointers, unsafe regions and indirect calls | Superseded |
| [0005](0005-whole-program-analysis.md)   | Whole-program analysis: cross-TU summaries and the compiler driver | Superseded |
| [0006](0006-precision.md)                | Precision: non-lexical loans, condition facts, element places and outcome-conditional summaries | Superseded |
| [0007](0007-resource-lifecycle.md)       | Resource lifecycle: leaks, release families and owned fields | Superseded |
| [0008](0008-pointer-validity.md)         | Pointer validity: null dereferences, uninitialized pointers, invalid releases and replaced values | Superseded |
| [0009](0009-value-conditional-behaviour.md) | Value-conditional behavior: scalar facts, guarded effects and inferred `noreturn` | Superseded |
| [0010](0010-shared-ownership.md)         | Shared ownership: reference counts, ownership by outcome and per-outcome facts | Superseded |
| [0011](0011-spatial-safety.md)           | Spatial safety: derived pointers, extents and bounds | Superseded |
| [0012](0012-spatial-safety-strings-and-fields.md) | Spatial safety II: strings, sized fields, offset relations and assumptions | Superseded |
| [0013](0013-interprocedural-heap-state.md) | Interprocedural heap state and value identity | Superseded |
| [0014](0014-pointer-identity-and-call-effects.md) | Pointer identity and precise call effects | Superseded |
| [0015](0015-array-and-container-ownership.md) | Array elements, range operations, and container ownership | Superseded |
| [0016](0016-compositional-call-checking.md) | Compositional call checking under caller alias relationships | Superseded |
| [0017](0017-c-integer-semantics-and-spatial-safety.md) | C integer semantics and compositional spatial safety | Superseded |
| [0018](0018-checked-code-and-safety-contracts.md) | Compositional safety contracts and checked code | Superseded |
| [0019](0019-practical-checked-memory-contracts.md) | Practical checked memory contracts for buffers and heap objects | Superseded |
| [0020](0020-scalable-modular-checked-analysis.md) | Scalable modular checked analysis | Superseded |
| [0021](0021-practical-c-traversal.md) | Practical C traversal and inductive buffer contracts | Superseded |
| [0022](0022-checked-c-interfaces.md) | Compositional checked interfaces for opaque pointers and callbacks | Superseded |
| [0023](0023-inductive-container-contracts.md) | Inductive ownership contracts for linked containers | Superseded |
| [0024](0024-checked-runtime-contracts.md) | Checked C runtime contracts and variadic interfaces | Superseded |
| [0025](0025-case-sensitive-checked-contracts.md) | Case-sensitive checked contracts and discriminated C objects | Superseded |
| [0026](0026-growable-buffer-contracts.md) | Inferred relational contracts for growable buffers and vectors | Superseded |
| [0027](0027-recursive-object-ownership.md) | Recursive object ownership and complete cleanup contracts | Superseded |
| [0028](0028-opaque-objects-and-library-state.md) | Inferred contracts for opaque objects and private library state | Superseded |
| [0029](0029-compositional-recursive-workflows.md) | Compositional invariants for recursive C workflows | Superseded |
| [0030](0030-prove-or-trap.md) | Prove or trap: one safety semantics with compiler-enforced checks | Implemented (analysis superseded by [0036](0036-deterministic-heap-reuse.md)) |
| [0031](0031-object-engine.md) | The object engine: a sound heap abstraction behind the engine seam | Superseded |
| [0032](0032-runtime-enforcement.md) | Runtime enforcement: an object table, guarded facets and a temporal backstop | Implemented |
| [0033](0033-drop-in-by-default.md) | Drop-in by default: no false stops on code WeaveC was never tuned on | Implemented |
| [0034](0034-fast-enforcement.md) | Fast enforcement, confirmed errors and a bounded analysis | Implemented |
| [0035](0035-guard-by-default.md) | Guard by default: every access guarded in the backend, the analysis advisory | Implemented (superseded in part by [0036](0036-deterministic-heap-reuse.md)) |
| [0036](0036-deterministic-heap-reuse.md) | Deterministic heap reuse: reuse after a sweep, the analysis deleted | Implemented (amended by [0037](0037-complete-sweep-and-colors.md)) |
| [0037](0037-complete-sweep-and-colors.md) | A complete sweep and object colors | Implemented (amended by [0038](0038-drop-in-everywhere.md)) |
| [0038](0038-drop-in-everywhere.md) | Drop-in everywhere | Accepted |
| [0039](0039-cxx.md) | C++ | Accepted |
| [0040](0040-actionable-reports.md) | Reports you can act on | Accepted |
| [0041](0041-safe-c.md) | Safe C | Accepted |
| [0042](0042-typed-memory.md) | Typed memory | Accepted |
| [0043](0043-ownership.md) | Ownership | Accepted |
| [0044](0044-safe-cxx.md) | Safe C++ | Accepted |
| [0045](0045-type-stable-memory.md) | Type-stable memory | Accepted |
| [0046](0046-thread-safety.md) | Thread safety | Accepted |
| [0047](0047-conversion-in-place.md) | Conversion in place | Accepted |
| [0048](0048-safe-code-without-the-shadow.md) | Safe code without the shadow | Accepted |
| [0049](0049-errors-that-carry-their-fix.md) | Errors that carry their fix | Accepted |
| [0050](0050-checked-once.md) | Checked once | Accepted |
| [0051](0051-nothing-undefined.md) | Nothing undefined | Implemented |
| [0052](0052-what-a-call-may-reach.md) | What a call may reach | Accepted |
| [0053](0053-callables-and-containers-by-their-loans.md) | Callables and containers by their loans | Accepted |
| [0054](0054-one-of-several-types.md) | One of several types | Accepted |
| [0055](0055-a-heap-for-safe-code.md) | A heap for safe code | Accepted |
| [0056](0056-bounds-without-declarations.md) | Bounds without declarations | Accepted |
| [0057](0057-foreign-code-by-contract.md) | Foreign code by contract | Accepted |
| [0058](0058-no-reuse-while-referenced.md) | No reuse while referenced | Accepted |
| [0059](0059-check-the-project.md) | Check the project | Accepted |
| [0060](0060-shared-state-in-one-thread.md) | Shared state in one thread | Accepted |
| [0061](0061-owners-from-uses.md) | Owners from uses | Accepted |
| [0062](0062-changes-no-rule-follows.md) | Changes no rule follows | Accepted |
| [0063](0063-owners-by-the-result.md) | Owners by the result | Accepted |
| [0064](0064-blocks-with-several-owners.md) | Blocks with several owners | Accepted |
| [0065](0065-leaks-at-exit.md) | Leaks at exit | Accepted |
| [0066](0066-what-a-call-preserves.md) | What a call preserves, and an arena | Accepted |
| [0067](0067-threads-in-safe-c.md) | Threads in safe C | Accepted |
| [0068](0068-references-to-aliased-objects.md) | References to aliased objects | Accepted |
| [0069](0069-kept-by-another-parameter.md) | Kept by another parameter | Accepted |
| [0070](0070-blocks-that-borrow.md) | Blocks that borrow | Accepted |
| [0071](0071-indexes-that-are-always-outside.md) | Indexes that are always outside | Accepted |
| [0072](0072-elements-that-are-borrowed.md) | Elements that are borrowed | Accepted |
| [0073](0073-coroutines.md) | Coroutines | Accepted |
| [0074](0074-iterators-that-may-be-the-end.md) | Iterators that may be the end | Accepted |
| [0075](0075-loops-in-several-threads.md) | Loops in several threads | Accepted |

The [roadmap](../roadmap.md) links each milestone to the RFCs that define it.
