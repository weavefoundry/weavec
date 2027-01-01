# RFC 0068: References to aliased objects

- **Status**: Accepted
- **Authors**: WeaveC authors
- **Created**: 2026-12-26
- **Tracking issue**: TBD
- **Supersedes / superseded by**: Amends
  [RFC 0047](0047-conversion-in-place.md) §5 (what `WEAVEC_ALIASED` says),
  [RFC 0052](0052-what-a-call-may-reach.md) §4 and §5 (what a call ends, what
  may be passed together) and
  [RFC 0058](0058-no-reuse-while-referenced.md) §2 (which blocks wait for a
  sweep).

## Summary

`class WEAVEC_ALIASED Node` says that other objects keep pointers to a `Node`.
The rules believed that of a pointer in a member, and of no other: a pointer in
a local or a parameter was still a borrow, which a call ended.

```cpp
parent->remove(child);           // was call-alias
Node *next = child->next();
parent->remove(child);
child = next;                    // was stale-borrow
Node *raw = node.get();
add(std::move(node));
return raw;                      // was escape
```

Now a pointer or a reference to an object of an aliased class is a _reference_
(RFC 0044 §8) wherever it is held. No call ends it, and it may be passed beside
what the callee changes. Nothing is lost by that: the block of such an object
always waits for a sweep, which looks at registers and stacks too, so that a
stale one reads its own block, zeroed. In exchange, a borrow into what an
aliased object _owns_ (its name, its list of children) ends at more changes
than before.

## Motivation

A tree whose nodes point to their parents is what most C++ programs that people
convert are built from: documents, scenes, syntax trees, widgets. With Rust
they become `Rc<RefCell<…>>` or an arena with indexes. `WEAVEC_ALIASED` lets
them stay as they are, and a trial with TinyXML (3,000 lines, converted in
place) showed where it did not: of the errors that were left for correct code,
the ones that no annotation could answer were calls such as
`parent->RemoveChild(child)`, a sibling read before a removal and used after it,
and a pointer to a node used after its owner was moved into the tree. The
programmer's answer was to look nodes up again by index, which is slower,
longer and no safer: the pointers in the members were never checked that way.

The same trial, and the probes made for this RFC, found the other side too. A
`std::string_view` of one node's name stayed good while a function changed
another node, which may be the same one:

```cpp
std::string label(Node &one, Node &other) {
  std::string_view name = one.name;
  other.rename("…");               // one and other may be one node
  return std::string(name);        // accepted; reads a released buffer
}
```

The caller could be relied on for that as long as `label(node, node)` was
`call-alias`. For an aliased class it cannot, whatever the caller writes:
`one` may have been reached through any pointer.

## Soundness

**Caught.** The function above, at its last line (`stale-borrow`); the same
through a pointer kept in a member (`node.parent->rename(…)`), through a
`std::unique_ptr` that may own the node, and for a change that may destroy the
node (`other.children.clear()`), as an iterator into a node's list. A pointer
to a node that a `std::vector`, a `std::unique_ptr`, a `std::shared_ptr` or a
map released reads zeros, or stops, and never another object.

**Not caught.** What a call changes out of the function's sight: a member
function called on `*child` that goes up to the parent and empties the list
that the caller is in the middle of, and a view of one node's name given to a
function together with another node that may be the same. Both stand in the
specification as (X6), as before. The checked build stops at them. In the fast
build they reach memory of the type they are for.

**No longer reported.** A pointer to a node that a call removed is used after
it. That was an error only where the rules could see it, and only in a local.
The fast build reads zeros there (a null pointer, an empty name, 0), and the
checked build reports `heap-use-after-free`.

**Assumptions.** None new. That the block of an aliased object waits rests on
the runtime alone, not on the rules.

## Detailed design

### 1. Blocks that hold an aliased object

A typed release of a heap block whose type holds an object of an aliased class
does as that of a block with a mark does (RFC 0058 §7), whether it has one or
not: the block is zeroed, goes through the quarantine, and is reused after a
sweep found no pointer to it in memory, a register or a stack.

The type says so, in the word that RFC 0062 §2 gave each type for what its
blocks hold: bit 63 (`WeavecRtHoldsAliased`), which stands for no type (the types
hash to the other 63). The runtime takes it to be held always. A slot of such
a pool names it with a flag, so that the short release (RFC 0055 §4) finds it in
the comparison that it makes anyway, and an allocation costs what it did.

A type holds one if it is of the class or of one derived from it, or has one as
a base, a member or an element. A class of the library that keeps its element
in raw bytes (a map's node, the block of a `std::make_shared`) holds one if a
type argument of the class, or of the class it is nested in, does. It does not
hold what it points to: a `std::vector<std::unique_ptr<Node>>`'s storage is
pooled as before.

A mark at the allocation was tried first. It is a store that the passes may
leave out where they see every use of the pointer, as they should, and those
are the uses this section is about.

What ends in place without a release is zeroed by its destructor (RFC 0047,
amendment 24): an element taken by `pop_back`, what a `std::optional` held.

### 2. References in locals

A type _refers to aliased objects_ if everything a value of it borrows is a
whole object of an aliased class: a pointer or an lvalue reference to one, a
container, an optional, a pair or an array of those, and a struct whose members
that borrow are such. An iterator, a span, a `std::string_view`, a lambda and
an erased callable do not.

A local of such a type

- is not ended by what a call of a function of the program changes or may
  change, through whatever the call was given;
- is not ended by a move of its owner. If a `std::unique_ptr` held the object,
  the local is a reference from then on: it may be returned;
- is ended as before by what the function itself does to the owner through the
  library (`owner.reset()`, `nodes.clear()`), and by the end of the scope of a
  local that is, or owns, the object.

An argument that is such a pointer or reference may be passed beside what the
callee may change: `parent.remove(*child)` and `both(node, *node.first())` are
no `call-alias`.

### 3. Borrows into what an aliased object owns

A borrow is into what an aliased object owns if it is of anything below the
object's own bytes: the characters of its `std::string`, an element of its
vector. A `std::string &` to a member itself is not: the bytes stay.

Such a borrow, held by a local that is not a reference by §2, ends at a change
of an object that another path leads to, if

- both may be the same object: their classes are the same or related, and the
  change is of the member that the borrow is into, or of one that is not known;
  or
- what changes may own the object the borrow is into, by its type.

"Another path" means two different parameters (one of them may be `*this`), a
parameter or a local and what a pointer loaded from memory leads to, or an owner
of aliased objects (`std::unique_ptr<Node> &`, a struct with a list of them) and
one of these. It does not mean two places of one object: what a node's child
does is not taken to change the node, so that a tree is walked in a range-based
`for`. A local object that a function made is a second path only to what is
borrowed from it, as the rest of the program cannot name it.

What a node's back pointer leads to is no part of what a borrow into the node is
into: a loop over a node's children is not one over its parent's.

The error is `stale-borrow`, and says that the object is of an aliased class.
Its answer is a copy (`std::string name = one.name;`), or to take the borrow
after the change.

### Interactions

- _Threads (RFC 0046)._ Unchanged. An aliased class that crosses to another
  thread is one that locks its members, or not shareable.
- _Safe C (RFC 0062)._ C has no `WEAVEC_ALIASED`. Its counterpart is what a
  caller's borrows hold while it calls.
- _The checked mode._ Unchanged. Every release goes through the quarantine there.
- _`weavec::cell`._ Still the way to have several owners change one value with a
  check. `WEAVEC_ALIASED` is for objects with one owner and many pointers.

### Implementation notes

`holdsAliased` in `lib/Frontend/SafeTypes.cpp`, `typeRecord` in
`lib/Frontend/GuardTypes.cpp`, `namedPool` and `heldPool` in
`runtime/weavec_alloc.c` (§1); `refersToAliased` and
`borrowsOfAliased` in `lib/Frontend/SafeCxxKinds.h`; `Reference`, `reachedBy`,
`endsAliased` and `invalidate` in `lib/Frontend/SafeCxxFlow.cpp`.

## Alternatives

**Errors as before, with a note that says to use an index.** This is what the
trial had. It rewrites the program, and the annotation then has little to say.

**A smart pointer for back pointers**, checked when it is used (a generational
handle, as `weavec::cell` checks its readers). It costs a word for each object
and a test for each use, and a conversion then touches every line that names a
node. A stale plain pointer already reads zeros.

**Only the stricter half (§3).** It closes the hole without the ease, and makes
the annotation cost more than it gives.

**Ending a loop over a node's children at every call of a function that is given
a child.** It would be sound against a child that empties its parent's list.
Every recursive walk of a tree would be an error, and its fix, an index loop,
hides the same mistake (the loop then skips a child instead).

## Drawbacks and risks

A program that allocates and releases many aliased objects sweeps more often:
see the gates. A stale pointer in a local, which was an error in a class with
the annotation, is now found by the checked build only.

## Testing

`test/Safe/cxx-aliased-references.cpp` (both halves),
`cxx-aliased-switching.cpp`, `test/Guards/aliased-removed.cpp` (a pointer in a
local after the removal), `aliased-blocks.cpp` (which blocks wait),
`aliased-destroyed.cpp` (an object ended in place).

## Documentation

The rules' pages `stale-borrow`, `call-alias` and `owner-path`; the guide
_Patterns in Safe C++_; the specification, (X3), (X6) and (R2).

## Open questions

None.

## Implementation amendments

1. **In C (§1, §2; RFC 0047 §5).** A garbage-collected heap in C owns its
   objects by a list, and everything else refers to them: `struct env *scope =
   make_env(h, outer);`. The rules took `scope` for a borrow below `h`, so that
   `define(h, scope, name, value)` was `call-alias`, and `scope` was
   `stale-borrow` after any call given `h`. Where the functions were in other
   files, and the types showed no more, the same program was accepted. RFC 0047
   left `WEAVEC_ALIASED` out of C because a change through a reference was
   `owner-path` there; since RFC 0062 it is not.

   `struct WEAVEC_ALIASED obj { … }` says of a struct what it says of a class. A
   struct that has one as a member, such as the `struct env { struct obj obj;
   … }` of an interpreter, is one too. Then, in Safe C:

   - the block of such an object always waits for a sweep (§1);
   - a local or a parameter that points to one is a reference: no call of a
     function of the program ends it. What the function itself releases by
     `free` it does not use afterwards, as before;
   - one may be passed beside what the callee changes; and what may change
     something through one may be passed beside an object that, by the types,
     none of the blocks it owns can hold, such as the heap;
   - what is borrowed _through_ one (`s = o->name;`) ends as before where the
     function sees the change. Two parameters may refer to one object now, which
     a function took to be apart. A change through the other is one that no rule
     follows, and RFC 0062 §2 applies: the type of the borrow is held for the
     call, so that its block is not reused. A caller holds what it borrowed
     through one, too;
   - an owner in what a parameter refers to is cleared in the statement after it
     was given up, as one behind any reference is (`owner-slot`).

   A parameter that is kept says `WEAVEC_ESCAPES`, as every other does in C: it
   is what tells a caller to place a local.

   The notes of `stale-borrow` and `call-alias` propose it where members of other
   structs refer to such objects. It is not a fix that is written: a struct that
   says so gives up errors that the rules would find, for zeros that the program
   reads. Tests: `test/Safe/aliased-structs.c`, `test/Guards/aliased-structs.c`,
   `test/Guards/aliased-heap.c`.
2. **Members and what is made from an object (§2).** A reference member to an
   object of an aliased class is a reference, as a pointer member is: a class
   with one is no view for it. What is made from an object of such a class, and
   can keep a reference to it and to nothing that it owns
   (`std::make_unique<Scan>(table(name))`, which returns a
   `std::unique_ptr<Operator>`), borrows nothing of it when some owner holds it
   in a block. An object in the function's own frame, in another's own bytes or
   a parameter's is borrowed as before, by the rule of kept addresses. Tests
   `test/Safe/cxx-made-from-members.cpp`, `cxx-lru-pools.cpp`.
3. **Owners of aliased objects borrow nothing (§2).** (2026-12-27) A document
   editor written in Safe C++, with a tree as the guide describes one (`Node
   *parent; std::vector<std::unique_ptr<Node>> children;`), found that the tree
   could not be built by a recursive function, copied, or taken apart in a loop:
   `node->append(parse(text))` was `call-alias`, and a node moved out of its
   parent ended with what that changed. A type is a reference to aliased objects
   (§2) if all that it borrows is, and `Node` was not, for its members lead to
   `Node` again. A type that is being looked into is now taken to be one, so a
   `std::unique_ptr<Node>` is. This follows. An owner that borrows nothing else,
   given by value, is apart from what the call changes. One that was taken out
   of a local or a temporary (`return Reader(text).read();`) outlives it, unless
   the local holds an aliased object in its own bytes (a member, a
   `std::optional`), to which a node may point; a pointer to an object whose
   owner ends is an error as before. What the object of a call keeps of an
   aliased object that it is given, and that no `WEAVEC_ESCAPES` says is kept
   (`command->apply(document)`, `count(node)`), is a reference: a member
   function that kept a view of a part would be the error itself. A temporary
   made from references only (`hub_.notify(Detaching{node})`, converted to a
   `std::variant` of events) is one beside what the call changes. And what is
   found through an iterator over a tree (`return &node;`, in a loop) outlives
   the iterator, which refers to the node and does not own it. A node that also
   has a `std::string_view` borrows what that is into. Tests
   `test/Safe/cxx-aliased-owners.cpp`, `cxx-aliased-events.cpp`.
4. **What a shared pointer leads to, and calls on the way (§3).** (2026-12-27)
   The rule D3 ended a borrow into what an aliased object owns at a change
   through another reference. An object that a `std::shared_ptr` led to was not
   taken for one, so that `const std::string &s = a->names[0];
   b->names.clear();` with two shared pointers to one node was accepted, and
   read what was freed. It is now, however the shared pointer was reached: a
   local, a member, an element, `weak_ptr::lock()`. The object it leads to stays
   while the pointer does, so changing the list that a shared pointer was found
   in ends nothing. What a member function of an aliased object returns, and an
   element or a part of one, are known to be of it. In the other direction, a
   walk that calls back (`walk(root, [&](Node &n) { n.rename(…); })`) is
   accepted if the function that walks holds nothing across the call that the
   callback may change. Tests `test/Safe/cxx-aliased-shared.cpp`,
   `cxx-accessor-changes.cpp`, `cxx-aliased-callbacks.cpp`.
5. **What an aliased object owns, after a change that no rule follows (§3;
   X6).** (2026-12-27) The rules see a change of an aliased object through what
   a call is given, by types. They do not see it through a pointer that an
   object keeps: `const std::string &s = n.names[0]; h.run(); use(s);`, where
   `h` has a member `Node *n` and `run` clears `n->names`. An error there would
   be one for every tree with an observer, so the call stayed accepted, and `s`
   could read the bytes of another string (Y2). In the fast mode the blocks now
   wait, as RFC 0062 has them wait for a C function. The dataflow notes a borrow
   into what an aliased object owns that is live across a call of the program's
   code (one whose body does more than look), and its later use, and a call that
   is given such a borrow, or that is made on such an object, and runs that code
   itself or in another argument. The function then keeps, while it runs, the
   types that the borrow can be into in its thread's word (`__weavec_rt_held`):
   the pointee's, and those of all that an object of it owns; every type, if the
   pointee is polymorphic or not known, or if the borrow is a pointer to bytes
   or a span of them, which may be into any object. A typed release of a block
   that holds one of them zeroes it and sends it through the quarantine and a
   sweep. So the borrow reads its own block, live or zeroed, or stops at a
   guard. The word is put back at each return, where the function is unwound
   through a cleanup, and where an exception is caught, by a safe function that
   keeps nothing too. To compare by types, the record of a C++ type says which
   it holds, bases and the library's room for a node's element included; before,
   it said every type, so that a C++ block waited whenever a C caller held
   anything. Only a function that borrows so pays: a load and two stores, and
   the wait of what its callees release of those types. What this leaves of X6
   for aliased objects: an object that ends in place, inside a block that stays,
   may be followed there by another of its type. Test
   `test/Guards/aliased-contents.cpp`.
6. **What a function finds and hands out (§2; X3).** (2026-12-28) A trial that
   wrote a compiler with a graph of instructions, blocks and functions, all of
   them `WEAVEC_ALIASED`, met twenty-four false errors of a few kinds. A
   reference to an object of an aliased class was one where it was a local, a
   member or an element, but not always where a call gave it, or where the types
   around it were deep: (a) What a function of the program gives (`Node
   *Worklist::pop()`, `std::shared_ptr<const Tree> Analyses::get(Node &)`) and
   that borrows nothing but whole objects of aliased classes, which what gave it
   cannot own, is such a reference, and not a borrow of the function's object or
   argument. Whether a type is made of nothing else is asked of each class in it
   once (`refersToAliased`), to any depth: a template between two classes of a
   graph made the answer "no". (b) Two of them that one owner gave are not the
   same object passed twice. (c) A pointer to an object of an aliased class is
   no block of the class that keeps it, though that has a destructor, and a
   container of them is no holder of what the class's derived ones may add. (d)
   An object that has a block of its own keeps its place in the list that owns
   it, `std::list<std::unique_ptr<Node>>::iterator self;`, as a reference, as it
   keeps a pointer. A local of the type is a borrow of the list, as before. (e)
   A local whose members name objects that a `std::unique_ptr` in it owns is
   returned: they stay where they are. (f) A `const` function whose body another
   file has, or one that is given an object as `const`, changes the edges of a
   node only by a path that no rule follows. A loop over them goes on, and their
   block waits as amendment 5 says. (g) A change of a member of one object ends
   a borrow into another only if the member's type could own what is borrowed
   (`each->name = "x"` in a loop over `node->edges()`). A pointer that a
   `std::shared_ptr` was made to share (`std::shared_ptr<Tree>(owner,
   &trees[0])`) is none of these: it is where it was told to point. Tests:
   `test/Safe/cxx-aliased-found.cpp`, `cxx-own-place.cpp`,
   `cxx-views-of-pointers.cpp`.
7. **Taking a node out.** An aliased object that has an owning link may be
   anyone's, so moving its link out (`n->prev->next = n->next`) and clearing it
   later was `owner-slot`: a call between the two could follow the link. Where
   nothing in between is called or released, and the link is cleared in the same
   block, nothing does, and it is accepted. Test `test/Safe/aliased-unlink.c`.
8. **Taking a node out and freeing it.** Amendment 7 asked for the link to be
   cleared; `n->prev->next = n->next; …; free(n);` leaves no link either. A
   release of the node itself in the same block counts as clearing it, if only
   releases are called in between: a function of the program may have a pointer
   to the node, and follow it. Test `test/Safe/aliased-unlink.c`.
9. **How deep the nearest aliased object is.** A borrow into what an object owns
   that also owns aliased ones (§3) was ended by a change of any of them, if it
   was two owners deep: in a `std::vector<Value>`, whose values are functions
   with names of parameters and a shared scope, a name was taken to be in a
   scope. The borrow says how deep it is, and the types say how deep the nearest
   aliased object can be; one that is no deeper than that object is not in it.
   What a type hides (a `std::function`, a class that others derive from) counts
   as near. The other way, a borrow that a function returned whose body is not
   here may be deeper than it says (amendment 98 of RFC 0053), and was asked
   only at the depth it showed: `table.find(1)` of a table with shared scopes,
   marked `WEAVEC_LIFETIMEBOUND`, was a borrow of the table alone, and a change
   of a scope that it was in went unseen. It is ended now if the table owns an
   aliased object at all. Where the body is here, it says the depth of a marked
   function's result too. Test `test/Safe/cxx-aliased-depths.cpp`.
10. **`weavec fix` finds a collected heap.** Amendment 1 asks for the annotation
    on the struct that the objects of a collected heap begin with, and every
    other annotation depends on it: without it the fixer made links borrows, and
    was left with errors that no edit ends. A collector that marks and sweeps
    shows itself: one function sets a member of an object to a constant, and
    another has a loop that tests that member, clears it in some objects and
    releases others (`findCollected`). A unit that has both says so in its
    ledger, with the edit, and the fixer writes it, if the units have any
    errors, before anything else and alone. It is a likely fix, taken out if it
    makes errors. (A block that is stored as its first member, `h->all =
    &p->head;`, is stored now too when the fixer asks which place owns it: RFC
    0061 §2.) Test: `test/Driver/safe-fix-collected.c`,
    `test/Convert/collected-values.c`, `test/Convert/collected-vm.c`. A member
    with a pointer to such an object is a reference, and is never made a borrow
    (`test/Safe/fix-literal.c`).
11. **Captured references.** `ui.on([&sprite] { sprite.show(); });`, where
    `sprite` is a reference to an object of an aliased class: the callable
    refers to the object as the local does. Which class the reference is to was
    found in the type of what holds the borrow, and a `std::function` has no
    such type, so a container with two callables, one of a node and one of its
    child of a derived class, was taken to be a borrow into what the node owns.
    A loan now says that a callable captured the whole object by a reference or
    a pointer to it (`Loan::whole`), and no call ends it. What the callable
    captured of what the object owns (`std::string &name = node.name;`) is a
    borrow, as before. Test: `test/Safe/cxx-aliased-captured.cpp`.
12. **Owners taken from a container that changes** (#91). A B+ tree splits a
    node: the leaves behind the middle move to a new node, `inner.kids.erase(…)`
    takes their empty places out, and the new node is returned. The leaves refer
    to one another (`next`), so that the new node was read as a borrow of the
    old one, which `erase` ended. An owner whose objects are in blocks, and
    which refers to objects of aliased classes only, is a borrow of nothing that
    a container loses after it was taken out. The note of a borrow by a class's
    pointer to its own kind says what to declare: `WEAVEC_ALIASED`. Tests:
    `test/Safe/cxx-aliased-taken.cpp`, `test/Guards/aliased-bplus-tree.cpp`.
13. **A walk while a function takes nodes out (amendment 1).** `next = c->next;
    if (…) drop(c); c = next;` was `stale-borrow` where `drop` calls a function
    of another file after the release, since the function's summary then said
    only that some node is gone. A local that points to an aliased struct is
    ended by no function of the program, by that way either. Test:
    `test/Safe/aliased-walk-release.c`.
14. **What is made from an object, and what callables capture.** Three things
    that a program of widgets needs were errors, though a pointer to an object
    of an aliased class is a reference wherever it is held.

    - *Callables.* A callable that is kept may capture such an object: `this`,
      `[&node]`, `[p = &node]`, a struct that has only such pointers or a shared
      pointer to a cell of one, and so may a functor, and a callable that is
      returned. It refers to the object as a struct with a pointer member does,
      with the same rules for one in a local: `node.on([&local] { … })` is an
      `escape` error if what keeps the handler outlives the local. What the
      handlers of an aliased object change when they run, no rule follows: a
      borrow from what such an object owns is held while the function calls
      (amendment 5). A callable that is given directly, beside an aliased object
      that it may change, is still `call-alias`; and so is everything that
      concerns threads (RFC 0046), which ask what a callable captures whatever
      its class.
    - *Objects that are made.* An object of a class of the program that is made
      from one of an aliased class (`std::make_unique<Menu>(ui)`) borrows the
      whole of it if all that the class can hold of it is a reference to the
      whole, and nothing if each constructor that may run says `WEAVEC_BORROWED`
      on the parameter. A constructor that says so and keeps the parameter, or a
      view of what it owns, is an `escape` error in its body.
    - *Views in places that a type does not show.* A view or a callable that is
      stored in a member of a class derived from the one that a parameter names
      (`if (auto *label = dynamic_cast<Label *>(&node)) label->text = name_;`)
      is stored where no caller sees it: an `escape` error in the function, as
      for a type that hides its members. It was none.

    What a handler refers to goes along with its owner: after
    `window.add(std::move(label))` the handlers that name the label refer to an
    object that the window owns now, and the local that gave it up is no part of
    it. Replacing that owner (`label = nullptr`) ends what refers to the object,
    where something is used afterwards that does.

    A class may be known to a file by its declaration alone, `class
    WEAVEC_ALIASED Window;`: references to its objects are references there, too.
    The unit records the name, and the link reports `definition-mismatch` if the
    definition, in another unit, does not say `WEAVEC_ALIASED`, by itself or by a
    class that it is derived from.

    Two arguments that are references to objects of related aliased classes may
    be one object: the body of the function that is called keeps its borrows
    apart (amendment 4), so its callers are not asked. And a copy of a shared
    pointer that such an object holds owns what it points to, whatever class
    that is of; a copy of one to a polymorphic object was taken for a borrow
    from the first object. Tests: `test/Safe/cxx-aliased-kept-callables.cpp`,
    `cxx-aliased-made.cpp`, `cxx-aliased-hidden-views.cpp`,
    `cxx-aliased-copies.cpp`, `test/Guards/aliased-handlers.cpp`,
    `test/Driver/definitions-aliased.cpp`.
15. **Objects made over aliased ones.** `std::make_unique<Scan>(table)`, where
    `Scan` has a `std::shared_ptr` to a table of nodes that refer to one
    another, was taken for a view of `table`, and could not be returned. If all
    that the object can borrow are whole objects of aliased classes, by the
    types of its members, and what it is given refers to such an object, it is a
    view only of the locals among that: its own share keeps the rest alive, and
    the references in there are checked as the class says.

## Measured gates

- The TinyXML trial's repros of errors for correct code: all twelve are
  accepted, one of them with an annotation that its note proposes. The converted
  library (3,000 lines) has no error, and nothing in it had to change for §3.
- The other converted C++ projects of the trials (26 files each), the C++ tests
  and the site's examples: no new error.
- A tree of 87,000 nodes with parent pointers, built twenty times, with
  8,000,000 more nodes added and removed one at a time: 1.0 s, as before (its
  nodes had marks already), with 11 sweeps of 12 ms each. The same with GCC and
  no checks: 0.23 s. The checked mode: 1.9 s.
- An old compiler, on `aliased-destroyed.cpp`: the pointer reads the elements of
  another object's vector. Now it stops.
