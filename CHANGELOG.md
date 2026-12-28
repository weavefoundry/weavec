# CHANGELOG


## [0.26.0](https://github.com/weavefoundry/weavec/compare/v0.25.0...v0.26.0) (2026-12-24)


### ⚠ BREAKING CHANGES

* reuse no block while a pointer to it is kept ([#88](https://github.com/weavefoundry/weavec/issues/88))
* reach foreign code only through a contract ([#87](https://github.com/weavefoundry/weavec/issues/87))
* find the bounds of pointers with no declaration ([#86](https://github.com/weavefoundry/weavec/issues/86))
* bound a checked conversion by its run of objects ([#83](https://github.com/weavefoundry/weavec/issues/83))
* give fast safe code a heap of per-thread pool entries ([#82](https://github.com/weavefoundry/weavec/issues/82))

### Features

* find the bounds of pointers with no declaration ([#86](https://github.com/weavefoundry/weavec/issues/86)) ([528733c](https://github.com/weavefoundry/weavec/commit/528733cb408cb463f2730959383e9c4425ec3efd))
* give fast safe code a heap of per-thread pool entries ([#82](https://github.com/weavefoundry/weavec/issues/82)) ([207bebd](https://github.com/weavefoundry/weavec/commit/207bebd0d4fc18d86a53ca24ab3bb3a816649624))
* reach foreign code only through a contract ([#87](https://github.com/weavefoundry/weavec/issues/87)) ([50cac56](https://github.com/weavefoundry/weavec/commit/50cac566cb456e457b7be5cba16dcb14be82aa20))
* reuse no block while a pointer to it is kept ([#88](https://github.com/weavefoundry/weavec/issues/88)) ([86b0bcf](https://github.com/weavefoundry/weavec/commit/86b0bcf64ee6cf8bebd497ed75e2fe802635a85e))


### Bug Fixes

* bound a checked conversion by its run of objects ([#83](https://github.com/weavefoundry/weavec/issues/83)) ([1f47ae9](https://github.com/weavefoundry/weavec/commit/1f47ae9cb82fb3cad7adb47f9adecf923ffacfc8))

## [0.25.0](https://github.com/weavefoundry/weavec/compare/v0.24.0...v0.25.0) (2026-11-25)


### ⚠ BREAKING CHANGES

* check values of one of several types ([#81](https://github.com/weavefoundry/weavec/issues/81))
* follow callables and containers by their loans ([#80](https://github.com/weavefoundry/weavec/issues/80))
* end Safe C++ borrows by what a call may reach ([#79](https://github.com/weavefoundry/weavec/issues/79))
* close five soundness holes in safe code ([#78](https://github.com/weavefoundry/weavec/issues/78))
* make safe functions free of undefined behavior ([#77](https://github.com/weavefoundry/weavec/issues/77))
* check each fact once in fast safe units ([#76](https://github.com/weavefoundry/weavec/issues/76))
* make rule errors carry fixes, and add --weavec-fix ([#75](https://github.com/weavefoundry/weavec/issues/75))
* check fast safe code against what it holds ([#74](https://github.com/weavefoundry/weavec/issues/74))
* convert existing C++ to safe C++ in place ([#73](https://github.com/weavefoundry/weavec/issues/73))
* make safe C++ free of data races ([#72](https://github.com/weavefoundry/weavec/issues/72))
* make safe code fast with type-stable memory ([#71](https://github.com/weavefoundry/weavec/issues/71))
* add Safe C++, checked for moves, borrows, and views ([#69](https://github.com/weavefoundry/weavec/issues/69))

### Features

* add Safe C++, checked for moves, borrows, and views ([#69](https://github.com/weavefoundry/weavec/issues/69)) ([c1056db](https://github.com/weavefoundry/weavec/commit/c1056dbf786c9251294edfabc98d85e86a26d88c))
* check each fact once in fast safe units ([#76](https://github.com/weavefoundry/weavec/issues/76)) ([2d56b9f](https://github.com/weavefoundry/weavec/commit/2d56b9f177823de014a7176a1c125d81e2e6acf7))
* check fast safe code against what it holds ([#74](https://github.com/weavefoundry/weavec/issues/74)) ([392b720](https://github.com/weavefoundry/weavec/commit/392b72011e6a475f28e3b3e7c1363e4abda502b1))
* check values of one of several types ([#81](https://github.com/weavefoundry/weavec/issues/81)) ([0f328ca](https://github.com/weavefoundry/weavec/commit/0f328caced568c9262b1ed67e0699582e2a7c39b))
* convert existing C++ to safe C++ in place ([#73](https://github.com/weavefoundry/weavec/issues/73)) ([59a4bd7](https://github.com/weavefoundry/weavec/commit/59a4bd7124398daca758d646da809dffc4b1b9cf))
* end Safe C++ borrows by what a call may reach ([#79](https://github.com/weavefoundry/weavec/issues/79)) ([0af7123](https://github.com/weavefoundry/weavec/commit/0af7123fcc758f2dbb9bfddacc9535142fa44e27))
* follow callables and containers by their loans ([#80](https://github.com/weavefoundry/weavec/issues/80)) ([8a305f8](https://github.com/weavefoundry/weavec/commit/8a305f8d60ca81d35a67f7e4e3a04fd0edfc481f))
* make rule errors carry fixes, and add --weavec-fix ([#75](https://github.com/weavefoundry/weavec/issues/75)) ([bffda03](https://github.com/weavefoundry/weavec/commit/bffda0365329f366526e77ab0ee954c86f714b24))
* make safe C++ free of data races ([#72](https://github.com/weavefoundry/weavec/issues/72)) ([3066dd7](https://github.com/weavefoundry/weavec/commit/3066dd728b0e141e15bac1b347dab64ecef831b9))
* make safe code fast with type-stable memory ([#71](https://github.com/weavefoundry/weavec/issues/71)) ([9b33263](https://github.com/weavefoundry/weavec/commit/9b33263428415983db7b4ed63c499a3c59581a41))
* make safe functions free of undefined behavior ([#77](https://github.com/weavefoundry/weavec/issues/77)) ([fecadb1](https://github.com/weavefoundry/weavec/commit/fecadb1768e52589f74c80672f23fb2ef01f2f18))


### Bug Fixes

* close five soundness holes in safe code ([#78](https://github.com/weavefoundry/weavec/issues/78)) ([b7c1295](https://github.com/weavefoundry/weavec/commit/b7c12956b6d519a7ce4ff88551a9b6978146c85e))

## v0.24.0 (2026-11-13)

### Features

- Add ownership to Safe C ([#67](https://github.com/weavefoundry/weavec/pull/67),
  [`8a7ce7e`](https://github.com/weavefoundry/weavec/commit/8a7ce7e4b240f2dc1de393d10fad699979583413))


## v0.23.0 (2026-11-11)

### Features

- Add typed C that trusts declared pointer bounds
  ([#66](https://github.com/weavefoundry/weavec/pull/66),
  [`442ac74`](https://github.com/weavefoundry/weavec/commit/442ac74fc3f201df86d937abf21a5507c43eaafb))


## v0.22.0 (2026-11-11)

### Features

- Add safe C functions, checked when compiled and run
  ([#65](https://github.com/weavefoundry/weavec/pull/65),
  [`5d384b4`](https://github.com/weavefoundry/weavec/commit/5d384b4b43072c49b2afb1574fa6a5ad751a8961))


## v0.21.0 (2026-11-10)

### Features

- Give every report its stacks, and name its object
  ([#64](https://github.com/weavefoundry/weavec/pull/64),
  [`0d5c79c`](https://github.com/weavefoundry/weavec/commit/0d5c79cb2799253a1650f207d55437a5ccc9551c))


## v0.20.0 (2026-11-08)

### Features

- Guard C++ with checked new, delete, and containers
  ([#57](https://github.com/weavefoundry/weavec/pull/57),
  [`d65bfc5`](https://github.com/weavefoundry/weavec/commit/d65bfc592a74fbb712703fb09536a4c9f4664e92))


## v0.19.1 (2026-11-08)

### Bug Fixes

- Publish releases and relax the weekly corpus gate
  ([#56](https://github.com/weavefoundry/weavec/pull/56),
  [`841d9f7`](https://github.com/weavefoundry/weavec/commit/841d9f738e64c4425aa0f9d83ca1a934dab4e699))


## v0.19.0 (2026-11-06)

### Chores

- Use American spelling throughout the repository
  ([#54](https://github.com/weavefoundry/weavec/pull/54),
  [`5b790bf`](https://github.com/weavefoundry/weavec/commit/5b790bfefca98a12215eee7c6179406822213d75))

### Features

- Share one runtime, check searches, and ship toolchains
  ([#55](https://github.com/weavefoundry/weavec/pull/55),
  [`854501a`](https://github.com/weavefoundry/weavec/commit/854501a0beacfa1c88f5ea380df85e94a8e9740e))


## v0.18.0 (2026-11-04)

### Features

- Complete the sweep, color objects, and poison returns
  ([#52](https://github.com/weavefoundry/weavec/pull/52),
  [`4ec7384`](https://github.com/weavefoundry/weavec/commit/4ec73842b01f638d2da89645bd7c610a888f4e0e))


## v0.17.0 (2026-10-28)

### Features

- Reuse freed memory after a sweep, and drop the analysis
  ([#49](https://github.com/weavefoundry/weavec/pull/49),
  [`d3c5b8c`](https://github.com/weavefoundry/weavec/commit/d3c5b8c9bc61808621fc32c4db2b7b52f0755102))


## v0.16.0 (2026-10-08)

### Features

- Guard every access by default ([#46](https://github.com/weavefoundry/weavec/pull/46),
  [`0f0d226`](https://github.com/weavefoundry/weavec/commit/0f0d2263aec1591fa55e52a322166a9ac07eed89))


## v0.15.0 (2026-10-06)

### Features

- Guard through shadow memory and confirm errors
  ([#45](https://github.com/weavefoundry/weavec/pull/45),
  [`ee50157`](https://github.com/weavefoundry/weavec/commit/ee50157d408ffd6b42c251bd244b194ab16ea9ee))


## v0.14.0 (2026-10-05)

### Documentation

- Polish the README ([#42](https://github.com/weavefoundry/weavec/pull/42),
  [`6047863`](https://github.com/weavefoundry/weavec/commit/60478632b61f338b891ebe33c1f56650242b3861))

### Features

- Build untuned C projects with default flags
  ([#43](https://github.com/weavefoundry/weavec/pull/43),
  [`e3fb58c`](https://github.com/weavefoundry/weavec/commit/e3fb58c448314e64ac583c415cfa1f47306f0281))


## v0.13.0 (2026-10-03)

### Features

- Enforce unresolved facets at run time with an object table
  ([#41](https://github.com/weavefoundry/weavec/pull/41),
  [`dc76d9a`](https://github.com/weavefoundry/weavec/commit/dc76d9aadcfac3966b3b4f2a18b942dca71743b6))


## v0.12.0 (2026-10-02)

### Features

- Replace the analysis engine with a sound object model
  ([#40](https://github.com/weavefoundry/weavec/pull/40),
  [`01bb1d2`](https://github.com/weavefoundry/weavec/commit/01bb1d22191894e228fd7e7cca1dfac5d6eda3c2))


## v0.11.0 (2026-09-22)

### Features

- Prove or trap every memory-safety operation
  ([#37](https://github.com/weavefoundry/weavec/pull/37),
  [`bdbd0a9`](https://github.com/weavefoundry/weavec/commit/bdbd0a941d7ad47af1bbf8df64b5f16957e8b029))


## v0.10.0 (2026-09-18)

### Documentation

- Launch WeaveC documentation site with Starlight
  ([`bbf14c3`](https://github.com/weavefoundry/weavec/commit/bbf14c3628c38ed0f34cd642ebabe58a461846da))

### Features

- Infer ownership transfer for attaching helpers
  ([#33](https://github.com/weavefoundry/weavec/pull/33),
  [`fcc3b46`](https://github.com/weavefoundry/weavec/commit/fcc3b46bee0556b220c7b0e0be792fc796252169))


## v0.9.0 (2026-09-15)

### Features

- Infer contracts for opaque objects and private state
  ([#31](https://github.com/weavefoundry/weavec/pull/31),
  [`7f160c2`](https://github.com/weavefoundry/weavec/commit/7f160c2eb5a054895a41a6f2cd96ff0127f75841))


## v0.8.0 (2026-09-15)

### Features

- Add recursive ownership and complete cleanup contracts
  ([#30](https://github.com/weavefoundry/weavec/pull/30),
  [`40e5b2b`](https://github.com/weavefoundry/weavec/commit/40e5b2b2d7f1821b5f593bd0bf9cce234c06a937))


## v0.7.0 (2026-09-13)

### Features

- Infer growable buffer and vector contracts ([#29](https://github.com/weavefoundry/weavec/pull/29),
  [`00575b9`](https://github.com/weavefoundry/weavec/commit/00575b9b9f9215d868a2f691a4931879d5600f66))


## v0.6.0 (2026-09-13)

### Features

- Add checked input cases and union member tracking
  ([#28](https://github.com/weavefoundry/weavec/pull/28),
  [`75b7f8d`](https://github.com/weavefoundry/weavec/commit/75b7f8d20b38264fe772f7b5d9b12b688ae5ba94))


## v0.5.0 (2026-09-12)

### Features

- Check C runtime and variadic interface contracts
  ([#27](https://github.com/weavefoundry/weavec/pull/27),
  [`4f05ecc`](https://github.com/weavefoundry/weavec/commit/4f05ecc162da02a7b2518606ff35525257a0da08))


## v0.4.0 (2026-09-12)

### Features

- Infer ownership contracts for linked containers
  ([#26](https://github.com/weavefoundry/weavec/pull/26),
  [`1f75ed5`](https://github.com/weavefoundry/weavec/commit/1f75ed576350a33161a16ab632f5dac64e99517b))


## v0.3.0 (2026-09-11)

### Features

- Check opaque pointers, callbacks, and allocator hooks
  ([#25](https://github.com/weavefoundry/weavec/pull/25),
  [`8ed6a1b`](https://github.com/weavefoundry/weavec/commit/8ed6a1b80866a5adaab6c9cf5e84acd6122e0640))


## v0.2.0 (2026-09-10)

### Continuous Integration

- Standardize GitHub release titles and notes
  ([`90caa95`](https://github.com/weavefoundry/weavec/commit/90caa9547e95c769f1118fbdc4c461bcd3bf604c))

### Features

- Add checked C traversal and buffer contracts
  ([#24](https://github.com/weavefoundry/weavec/pull/24),
  [`0cb8a6c`](https://github.com/weavefoundry/weavec/commit/0cb8a6c8c6f512afdb4ad28450b587b9ec46cd5f))


## v0.1.0 (2026-09-09)

### Continuous Integration

- Publish versioned source releases on GitHub
  ([`158f7fb`](https://github.com/weavefoundry/weavec/commit/158f7fb03c029a81161c5b4c4c33cf2f3bf3e88e))

- Run only security queries in the CodeQL workflow
  ([#6](https://github.com/weavefoundry/weavec/pull/6),
  [`67fd113`](https://github.com/weavefoundry/weavec/commit/67fd113c8c720fea02d19133c95ef9d1f6f4bc26))

### Documentation

- Add RFC process with ownership model and dataflow RFCs
  ([#1](https://github.com/weavefoundry/weavec/pull/1),
  [`94f1d1a`](https://github.com/weavefoundry/weavec/commit/94f1d1af9c4863be4fd12ce51f6657ddf9a2d3a6))

### Features

- Accelerate analysis with validated incremental caching
  ([#21](https://github.com/weavefoundry/weavec/pull/21),
  [`c4414d4`](https://github.com/weavefoundry/weavec/commit/c4414d493b09b5082e0fa86bb976fbe8d9e371b7))

- Add C integer semantics and compositional bounds checks
  ([#18](https://github.com/weavefoundry/weavec/pull/18),
  [`fb90a22`](https://github.com/weavefoundry/weavec/commit/fb90a229a0b1d8c46426bc0622943bf0199b53c3))

- Add checked code and compositional safety contracts
  ([#19](https://github.com/weavefoundry/weavec/pull/19),
  [`ed3f712`](https://github.com/weavefoundry/weavec/commit/ed3f712112b6c9ef2f890002f05aa7c81409928f))

- Add checked memory contracts for buffers and heap
  ([#20](https://github.com/weavefoundry/weavec/pull/20),
  [`b5805f5`](https://github.com/weavefoundry/weavec/commit/b5805f5abbbfd6dd98ea7e0fe38f3eabfe5601fa))

- Add derived pointers, extents, and bounds checking
  ([#12](https://github.com/weavefoundry/weavec/pull/12),
  [`ef2fa59`](https://github.com/weavefoundry/weavec/commit/ef2fa59bd8de8d7502af9573205b8a82039a3bf3))

- Add leak detection and release-family checking
  ([#8](https://github.com/weavefoundry/weavec/pull/8),
  [`6b88a3c`](https://github.com/weavefoundry/weavec/commit/6b88a3c7e7f0d0786e3fdaccd1760ab04511b962))

- Add non-lexical loans and outcome-conditional summaries
  ([#7](https://github.com/weavefoundry/weavec/pull/7),
  [`481f187`](https://github.com/weavefoundry/weavec/commit/481f1875fc4b0f44628888b40e6a213ea891f9ac))

- Add null, uninitialized, and invalid-release checks
  ([#9](https://github.com/weavefoundry/weavec/pull/9),
  [`55d4741`](https://github.com/weavefoundry/weavec/commit/55d4741c3640eab8ad77336e53b8bcd759a4cc51))

- Add raw pointers, unsafe regions, and indirect calls
  ([#4](https://github.com/weavefoundry/weavec/pull/4),
  [`bc454bf`](https://github.com/weavefoundry/weavec/commit/bc454bffb99703216b99357ed7ae466547cb9cb1))

- Add scalar facts, guarded summaries, and noreturn checks
  ([#10](https://github.com/weavefoundry/weavec/pull/10),
  [`3a60ee2`](https://github.com/weavefoundry/weavec/commit/3a60ee275efbd1825d37d9f74e3aee328dbb8dcd))

- Add string facts, sized fields, and offset relations
  ([#13](https://github.com/weavefoundry/weavec/pull/13),
  [`6819eb4`](https://github.com/weavefoundry/weavec/commit/6819eb4ed94bed025545475204ad2280f45c55c9))

- Add whole-program analysis and weavec-cc driver
  ([#5](https://github.com/weavefoundry/weavec/pull/5),
  [`260e27b`](https://github.com/weavefoundry/weavec/commit/260e27b180f8cac44c5c8990e7854f497cc748eb))

- Implement sound intra-procedural ownership checking
  ([#2](https://github.com/weavefoundry/weavec/pull/2),
  [`d8071e4`](https://github.com/weavefoundry/weavec/commit/d8071e4ccf58c688387cb0f1ad54488ee9379cc4))

- Infer function summaries and check calls against them
  ([#3](https://github.com/weavefoundry/weavec/pull/3),
  [`af74fe5`](https://github.com/weavefoundry/weavec/commit/af74fe56a2872bea1e0a1a8849bb7bc1d3e16fc0))

- Model reference counts and per-outcome ownership
  ([#11](https://github.com/weavefoundry/weavec/pull/11),
  [`b9c34bd`](https://github.com/weavefoundry/weavec/commit/b9c34bdad2fb3e3260c47b52b52efac3b6702564))

- Preserve heap state and allocation-time bounds
  ([#14](https://github.com/weavefoundry/weavec/pull/14),
  [`1815b67`](https://github.com/weavefoundry/weavec/commit/1815b67d651428f12165af916b5c06d62d9a3c49))

- Preserve pointer alias relationships across calls
  ([#17](https://github.com/weavefoundry/weavec/pull/17),
  [`910dc8a`](https://github.com/weavefoundry/weavec/commit/910dc8a801e3fd6d46c1ef3deb57bcc88c439bab))

- Preserve pointer identity and resolve callback effects
  ([#15](https://github.com/weavefoundry/weavec/pull/15),
  [`cafee09`](https://github.com/weavefoundry/weavec/commit/cafee09054b59b8549b4fb49150715cd6b4d899e))

- Scaffold WeaveC with layered Clang build, tests, CI, and docs
  ([`cb0535c`](https://github.com/weavefoundry/weavec/commit/cb0535c2fd94fe085a321cb13d3365f5d670fb89))

- Track ownership across arrays and containers
  ([#16](https://github.com/weavefoundry/weavec/pull/16),
  [`a5583dc`](https://github.com/weavefoundry/weavec/commit/a5583dc4999f319dbb089b9f16a93c1c2eef862b))
