//===- GuardCompares.cpp - Comparisons moved out of loops -----------------===//
//
// Part of WeaveC, under the Apache License v2.0 with LLVM Exceptions.
// See LICENSE for license information.
// SPDX-License-Identifier: Apache-2.0 WITH LLVM-exception
//
//===----------------------------------------------------------------------===//
//
// RFC 0042 amendment 37. A safe function compares each access with its bound
// (`offset < size`), and the program stops where one does not hold. In a loop
// that is a comparison for each iteration, and a way out of the loop, for
// which the vectorizer leaves it alone.
//
// Before the vectorizer, a loop gets a second version where what a comparison
// compares moves by the same step in each iteration and the bound does not
// change: over at most `count` iterations it then goes from its first value
// to `first + step * count`, and if it does so without wrapping, and the
// comparison holds for both, it holds for all between. The preheader asks
// that of every such comparison; the version without them runs if they all
// hold, and the loop as it was otherwise, which stops where it did before.
//
// A number narrower than 64 bits (an `int` index) that the loop converts may
// wrap where the converted one would not: that it does not is asked too.
//
//===----------------------------------------------------------------------===//

#include "GuardPassImpl.h"

#include "llvm/Analysis/LoopInfo.h"
#include "llvm/Analysis/ScalarEvolution.h"
#include "llvm/Analysis/ScalarEvolutionExpressions.h"
#include "llvm/IR/Dominators.h"
#include "llvm/IR/Intrinsics.h"
#include "llvm/IR/PatternMatch.h"
#include "llvm/Transforms/Utils/BasicBlockUtils.h"
#include "llvm/Transforms/Utils/Cloning.h"
#include "llvm/Transforms/Utils/ScalarEvolutionExpander.h"
#include "llvm/Transforms/Utils/ValueMapper.h"

#include <optional>
#include <vector>

namespace weavec::frontend::guard {

/// The most blocks and instructions of a loop that is copied, and the most
/// questions its preheader asks.
static constexpr unsigned MaxBlocks = 48;
static constexpr unsigned MaxInstructions = 400;
static constexpr unsigned MaxQuestions = 24;
/// The fewest iterations that pay for the questions.
static constexpr unsigned MinTrip = 12;

namespace {

/// What a number of the loop is in its first iteration and what each adds to
/// it. It must stay a number of `bits` bits.
struct Course {
  const llvm::SCEV *start = nullptr;
  const llvm::SCEV *step = nullptr;
  unsigned bits = 64;
  bool isSigned = false;
};

/// A comparison that leaves the loop unless it holds (unless it does not,
/// with `negated`): `course`, `predicate`, `bound`.
struct Compared {
  /// Where the terminator, or an `and` of several, uses it.
  llvm::Use *use = nullptr;
  bool negated = false;
  llvm::CmpInst::Predicate predicate = llvm::CmpInst::BAD_ICMP_PREDICATE;
  Course course;
  const llvm::SCEV *bound = nullptr;
};

/// Rewrites a number that the loop computes with conversions from narrower
/// ones so that it has one step, and lists what may not wrap for that.
class Widener : public llvm::SCEVRewriteVisitor<Widener> {
public:
  Widener(llvm::ScalarEvolution &evolution, const llvm::Loop &loop,
          std::vector<Course> &needs)
      : SCEVRewriteVisitor(evolution), loop(loop), needs(needs) {}

  // NOLINTBEGIN(readability-identifier-naming,
  // bugprone-derived-method-shadowing-base-method): LLVM's visitor calls these
  // by name.
  const llvm::SCEV *visitZeroExtendExpr(const llvm::SCEVZeroExtendExpr *each) {
    return widened(*each, false);
  }
  const llvm::SCEV *visitSignExtendExpr(const llvm::SCEVSignExtendExpr *each) {
    return widened(*each, true);
  }
  // NOLINTEND(readability-identifier-naming,
  // bugprone-derived-method-shadowing-base-method)

private:
  const llvm::SCEV *widened(const llvm::SCEVCastExpr &cast, bool isSigned) {
    const llvm::SCEV *from = visit(cast.getOperand());
    const auto convert = [&](const llvm::SCEV *value, bool asSigned) {
      return asSigned ? SE.getSignExtendExpr(value, cast.getType())
                      : SE.getZeroExtendExpr(value, cast.getType());
    };
    const auto *moves = llvm::dyn_cast<llvm::SCEVAddRecExpr>(from);
    if (moves == nullptr || moves->getLoop() != &loop || !moves->isAffine() ||
        cast.getType()->getScalarSizeInBits() > 64)
      return convert(from, isSigned);
    const llvm::SCEV *start = moves->getStart();
    const llvm::SCEV *step = moves->getStepRecurrence(SE);
    needs.push_back({.start = start,
                     .step = step,
                     .bits = from->getType()->getScalarSizeInBits(),
                     .isSigned = isSigned});
    return SE.getAddRecExpr(convert(start, isSigned), convert(step, true),
                            &loop, llvm::SCEV::FlagAnyWrap);
  }

  const llvm::Loop &loop;
  std::vector<Course> &needs;
};

/// The questions of one loop, asked at the end of `block`.
class Questions {
public:
  Questions(ModuleContext &module, llvm::ScalarEvolution &evolution,
            llvm::Instruction *before, const llvm::SCEV *count)
      : module(module), expander(evolution, "weavec.compare"), before(before),
        builder(before),
        trips(expander.expandCodeFor(count, module.i64, before)) {
    ask(builder.CreateICmpSGE(trips, llvm::ConstantInt::get(module.i64, 0)));
  }

  /// That `course` stays a number of its width.
  void staysInside(const Course &course) { (void)travel(course); }

  /// That `each` holds in the first iteration and in the last.
  void holds(const Compared &each) {
    const Travel traveled = travel(each.course);
    llvm::Value *bound = widen(each.bound, each.course.isSigned);
    ask(builder.CreateICmp(each.predicate, traveled.first, bound));
    ask(builder.CreateICmp(each.predicate, traveled.last, bound));
  }

  [[nodiscard]] llvm::Value *all() const { return answer; }

private:
  struct Travel {
    llvm::Value *first;
    llvm::Value *last;
  };

  void ask(llvm::Value *question) {
    // (Each on its own: what is no number in one says nothing of another.)
    question = builder.CreateFreeze(question);
    answer = answer == nullptr
                 ? question
                 : builder.CreateAnd(answer, question, "weavec.compared");
  }

  llvm::Value *widen(const llvm::SCEV *value, bool isSigned) {
    llvm::Value *expanded = expander.expandCodeFor(value, nullptr, before);
    builder.SetInsertPoint(before);
    return isSigned ? builder.CreateSExt(expanded, module.i64)
                    : builder.CreateZExt(expanded, module.i64);
  }

  /// Where `course` starts and ends, computed as signed 64-bit numbers: that
  /// this does not overflow and both are numbers of its width is asked.
  Travel travel(const Course &course) {
    llvm::Value *first = widen(course.start, course.isSigned);
    llvm::Value *step = widen(course.step, true);
    llvm::Value *span = builder.CreateBinaryIntrinsic(
        llvm::Intrinsic::smul_with_overflow, step, trips);
    llvm::Value *end = builder.CreateBinaryIntrinsic(
        llvm::Intrinsic::sadd_with_overflow, first,
        builder.CreateExtractValue(span, 0));
    ask(builder.CreateNot(builder.CreateExtractValue(span, 1)));
    ask(builder.CreateNot(builder.CreateExtractValue(end, 1)));
    llvm::Value *last = builder.CreateExtractValue(end, 0);
    if (!course.isSigned && course.bits == 64) {
      ask(builder.CreateICmpSGE(first, llvm::ConstantInt::get(module.i64, 0)));
      ask(builder.CreateICmpSGE(last, llvm::ConstantInt::get(module.i64, 0)));
    } else if (course.bits < 64) {
      llvm::Type *narrow = builder.getIntNTy(course.bits);
      llvm::Value *back = builder.CreateTrunc(last, narrow);
      ask(builder.CreateICmpEQ(
          last, course.isSigned ? builder.CreateSExt(back, module.i64)
                                : builder.CreateZExt(back, module.i64)));
    }
    return {.first = first, .last = last};
  }

  ModuleContext &module;
  llvm::SCEVExpander expander;
  llvm::Instruction *before;
  llvm::IRBuilder<> builder;
  llvm::Value *trips;
  llvm::Value *answer = nullptr;
};

/// What can be asked of one loop.
class Comparisons {
public:
  Comparisons(const llvm::Loop &loop, llvm::ScalarEvolution &evolution,
              const llvm::DominatorTree &dominators)
      : loop(loop), evolution(evolution), dominators(dominators),
        expander(evolution, "") {}

  /// The comparisons that leave the loop for a block that does not return.
  bool find() {
    llvm::SmallVector<llvm::BasicBlock *, 8> exiting;
    loop.getExitingBlocks(exiting);
    for (llvm::BasicBlock *block : exiting) {
      auto *branch = llvm::dyn_cast<llvm::CondBrInst>(block->getTerminator());
      const unsigned out =
          branch != nullptr && loop.contains(branch->getSuccessor(0)) ? 1 : 0;
      if (branch != nullptr &&
          llvm::isa<llvm::UnreachableInst>(
              branch->getSuccessor(out)->getTerminator())) {
        leaves(branch->getOperandUse(0), /*wanted=*/out == 1,
               [&](Compared each) {
                 if (notReached(each))
                   compared.push_back(each);
               });
        branches.push_back(branch);
        continue;
      }
      const llvm::SCEV *known = evolution.getExitCount(&loop, block);
      if (!llvm::isa<llvm::SCEVCouldNotCompute>(known))
        counts(known);
      else if (branch != nullptr &&
               dominators.dominates(block, loop.getLoopLatch()))
        leaves(branch->getOperandUse(0), /*wanted=*/out == 1,
               [&](const Compared &each) { countBy(each); });
    }
    if (compared.empty() || taken.empty() ||
        (compared.size() * 2) + needs.size() + ends.size() > MaxQuestions)
      return false;
    count = evolution.getUMinExpr(taken, /*Sequential=*/true);
    return expandable(count);
  }

  const llvm::Loop &loop;
  llvm::ScalarEvolution &evolution;
  const llvm::DominatorTree &dominators;
  llvm::SCEVExpander expander;
  std::vector<llvm::CondBrInst *> branches;
  std::vector<Compared> compared;
  /// What must hold for `count` to be the most that the loop goes on.
  std::vector<Compared> ends;
  std::vector<Course> needs;
  const llvm::SCEV *count = nullptr;

private:
  /// `i != n`, which the optimizer makes of `i < n` for a loop that counts up
  /// one at a time: it is asked whether `i` stays below `n` (above, where it
  /// counts down), which is more.
  [[nodiscard]] bool notReached(Compared &each) const {
    if (each.predicate != llvm::CmpInst::ICMP_NE || each.course.step->isZero())
      return true;
    if (evolution.isKnownPositive(each.course.step))
      each.predicate = llvm::CmpInst::ICMP_ULT;
    else if (evolution.isKnownNegative(each.course.step))
      each.predicate = llvm::CmpInst::ICMP_UGT;
    else
      return false;
    return true;
  }

  void counts(const llvm::SCEV *each) {
    if (each->getType()->getScalarSizeInBits() <= 64)
      taken.push_back(evolution.getNoopOrZeroExtend(
          each, llvm::Type::getInt64Ty(each->getType()->getContext())));
  }

  /// `i <= n`, or `p >= start` with `p--`: LLVM does not know how often the
  /// loop goes on, for `i` may wrap where `n` is the largest number. It does
  /// not where a step from `n` is still a number, which is asked.
  void countBy(const Compared &each) {
    using llvm::CmpInst;
    const auto *step = llvm::dyn_cast<llvm::SCEVConstant>(each.course.step);
    if (step == nullptr || step->getAPInt().isZero() ||
        step->getAPInt().isMinSignedValue())
      return;
    const bool rises = step->getAPInt().isStrictlyPositive();
    const CmpInst::Predicate stays = each.predicate;
    const bool isSigned = each.course.isSigned;
    const CmpInst::Predicate less =
        isSigned ? CmpInst::ICMP_SLT : CmpInst::ICMP_ULT;
    if (CmpInst::isEquality(stays) ||
        (CmpInst::getStrictPredicate(stays) == less) != rises)
      return;
    const llvm::APInt by = step->getAPInt().abs();
    const llvm::SCEV *first = each.course.start;
    const llvm::SCEV *last = each.bound;
    if (rises)
      last = isSigned ? evolution.getSMaxExpr(first, last)
                      : evolution.getUMaxExpr(first, last);
    else
      last = isSigned ? evolution.getSMinExpr(first, last)
                      : evolution.getUMinExpr(first, last);
    const llvm::SCEV *way = rises ? evolution.getMinusSCEV(last, first)
                                  : evolution.getMinusSCEV(first, last);
    const unsigned bits = by.getBitWidth();
    // Up to the bound and once more, or up to the last before it.
    if (CmpInst::isNonStrictPredicate(stays))
      counts(evolution.getAddExpr(
          evolution.getUDivExpr(way, evolution.getConstant(by)),
          evolution.getOne(way->getType())));
    else
      counts(evolution.getUDivExpr(
          evolution.getAddExpr(way, evolution.getConstant(by - 1)),
          evolution.getConstant(by)));
    llvm::APInt limit = isSigned ? llvm::APInt::getSignedMaxValue(bits) - by
                                 : llvm::APInt::getMaxValue(bits) - by;
    if (!rises)
      limit = isSigned ? llvm::APInt::getSignedMinValue(bits) + by : by;
    Compared end;
    if (isSigned)
      end.predicate = rises ? CmpInst::ICMP_SLE : CmpInst::ICMP_SGE;
    else
      end.predicate = rises ? CmpInst::ICMP_ULE : CmpInst::ICMP_UGE;
    end.course = {.start = each.bound,
                  .step = evolution.getZero(each.bound->getType()),
                  .bits = bits,
                  .isSigned = isSigned};
    end.bound = evolution.getConstant(limit);
    ends.push_back(end);
  }

  llvm::SmallVector<llvm::SCEVUse, 4> taken;

  [[nodiscard]] bool expandable(const llvm::SCEV *each) const {
    return evolution.isLoopInvariant(each, &loop) &&
           expander.isSafeToExpandAt(each,
                                     loop.getLoopPreheader()->getTerminator());
  }

  /// The comparisons that `use` is made of: the loop goes on where each is
  /// `wanted`.
  void leaves(llvm::Use &use, bool wanted,
              llvm::function_ref<void(const Compared &)> give) {
    using namespace llvm::PatternMatch;
    llvm::Value *condition = use.get();
    if (auto *negated = llvm::dyn_cast<llvm::BinaryOperator>(condition);
        negated != nullptr && match(negated, m_Not(m_Value()))) {
      leaves(negated->getOperandUse(0), !wanted, give);
      return;
    }
    if (auto *both = llvm::dyn_cast<llvm::Instruction>(condition);
        both != nullptr && loop.contains(both) &&
        (wanted ? match(both, m_LogicalAnd(m_Value(), m_Value()))
                : match(both, m_LogicalOr(m_Value(), m_Value())))) {
      const bool selects = llvm::isa<llvm::SelectInst>(both);
      leaves(both->getOperandUse(0), wanted, give);
      leaves(both->getOperandUse(selects && !wanted ? 2 : 1), wanted, give);
      return;
    }
    const auto *compare = llvm::dyn_cast<llvm::ICmpInst>(condition);
    if (compare == nullptr || !loop.contains(compare))
      return;
    if (std::optional<Compared> found = read(*compare, wanted)) {
      found->use = &use;
      found->negated = !wanted;
      give(*found);
    }
  }

  std::optional<Compared> read(const llvm::ICmpInst &compare, bool wanted) {
    llvm::CmpInst::Predicate predicate =
        wanted ? compare.getPredicate() : compare.getInversePredicate();
    if (!evolution.isSCEVable(compare.getOperand(0)->getType()))
      return std::nullopt;
    std::vector<Course> without;
    const auto number = [&](const llvm::Value *value) {
      const llvm::SCEV *of =
          evolution.getSCEV(const_cast<llvm::Value *>(value)); // NOLINT
      if (of->getType()->isPointerTy())
        of = evolution.getLosslessPtrToIntExpr(of);
      return llvm::isa<llvm::SCEVCouldNotCompute>(of)
                 ? of
                 : Widener(evolution, loop, without).visit(of);
    };
    const llvm::SCEV *left = number(compare.getOperand(0));
    const llvm::SCEV *right = number(compare.getOperand(1));
    if (llvm::isa<llvm::SCEVCouldNotCompute>(left) ||
        llvm::isa<llvm::SCEVCouldNotCompute>(right) ||
        left->getType()->getScalarSizeInBits() > 64)
      return std::nullopt;
    if (evolution.isLoopInvariant(left, &loop)) {
      std::swap(left, right);
      predicate = llvm::CmpInst::getSwappedPredicate(predicate);
    }
    if (!expandable(right))
      return std::nullopt;
    Compared found;
    found.predicate = predicate;
    found.bound = right;
    found.course.bits = left->getType()->getScalarSizeInBits();
    found.course.isSigned = llvm::CmpInst::isSigned(predicate);
    if (const auto *moves = llvm::dyn_cast<llvm::SCEVAddRecExpr>(left);
        moves != nullptr && moves->getLoop() == &loop && moves->isAffine() &&
        predicate != llvm::CmpInst::ICMP_EQ) {
      found.course.start = moves->getStart();
      found.course.step = moves->getStepRecurrence(evolution);
    } else if (evolution.isLoopInvariant(left, &loop)) {
      found.course.start = left;
      found.course.step = evolution.getZero(left->getType());
    } else {
      return std::nullopt;
    }
    if (!expandable(found.course.start) || !expandable(found.course.step) ||
        !llvm::all_of(without, [&](const Course &each) {
          return expandable(each.start) && expandable(each.step);
        }))
      return std::nullopt;
    llvm::append_range(needs, without);
    return found;
  }
};

} // namespace

/// Whether `loop` can be copied.
static bool copyable(const llvm::Loop &loop) {
  if (loop.getLoopPreheader() == nullptr || !loop.hasDedicatedExits() ||
      loop.getNumBlocks() > MaxBlocks || !loop.isSafeToClone())
    return false;
  unsigned instructions = 0;
  for (const llvm::BasicBlock *block : loop.blocks())
    for (const llvm::Instruction &instruction : *block) {
      if (++instructions > MaxInstructions)
        return false;
      if (const auto *call = llvm::dyn_cast<llvm::CallBase>(&instruction);
          call != nullptr && ModuleContext::isScope(*call))
        return false;
      // (A value that is used after the loop without a phi.)
      if (llvm::any_of(instruction.users(), [&](const llvm::User *user) {
            const auto *used = llvm::dyn_cast<llvm::Instruction>(user);
            return used != nullptr && !loop.contains(used) &&
                   !llvm::isa<llvm::PHINode>(used);
          }))
        return false;
    }
  return true;
}

void copyLoop(llvm::Loop &loop, llvm::Value *enough, llvm::BasicBlock *test,
              llvm::Value *answer, llvm::ValueToValueMapTy &map,
              llvm::SmallVectorImpl<llvm::BasicBlock *> &blocks,
              llvm::DominatorTree &dominators, llvm::LoopInfo &loops) {
  llvm::BasicBlock *check = test->getSinglePredecessor();
  llvm::SmallVector<llvm::BasicBlock *, 4> exits;
  loop.getUniqueExitBlocks(exits);
  llvm::BasicBlock *preheader =
      llvm::SplitBlock(test, test->getTerminator(), &dominators, &loops,
                       nullptr, test->getName() + ".hold");
  const llvm::Loop *guarded = llvm::cloneLoopWithPreheader(
      preheader, test, &loop, map, ".guarded", &loops, &dominators, blocks);
  llvm::remapInstructionsInBlocks(blocks, map);
  llvm::BasicBlock *other = guarded->getLoopPreheader();
  const auto branch = [other](llvm::BasicBlock *block, llvm::Value *condition,
                              llvm::BasicBlock *taken) {
    llvm::Instruction *old = block->getTerminator();
    llvm::IRBuilder<>(old).CreateCondBr(condition, taken, other);
    old->eraseFromParent();
  };
  branch(test, answer, preheader);
  branch(check, enough, test);
  dominators.recalculate(*check->getParent());
  // The exits' phis take each value from either loop.
  for (llvm::BasicBlock *exit : exits)
    for (llvm::PHINode &phi : exit->phis()) {
      const unsigned incoming = phi.getNumIncomingValues();
      for (unsigned at = 0; at < incoming; ++at) {
        const llvm::BasicBlock *from = phi.getIncomingBlock(at);
        if (!loop.contains(from))
          continue;
        llvm::Value *value = phi.getIncomingValue(at);
        if (llvm::Value *copy = map.lookup(value))
          value = copy;
        phi.addIncoming(value, llvm::cast<llvm::BasicBlock>(map[from]));
      }
    }
}

/// What `condition` is, now that comparisons in it are constants.
static std::optional<bool> settled(const llvm::Value *condition) {
  using namespace llvm::PatternMatch;
  if (const auto *constant = llvm::dyn_cast<llvm::ConstantInt>(condition))
    return !constant->isZero();
  const llvm::Value *first = nullptr;
  const llvm::Value *second = nullptr;
  if (match(condition, m_Not(m_Value(first)))) {
    const std::optional<bool> negated = settled(first);
    return negated ? std::optional(!*negated) : std::nullopt;
  }
  const bool both =
      match(condition, m_LogicalAnd(m_Value(first), m_Value(second)));
  if (!both && !match(condition, m_LogicalOr(m_Value(first), m_Value(second))))
    return std::nullopt;
  const std::optional<bool> one = settled(first);
  const std::optional<bool> other = settled(second);
  if (one == std::optional(!both) || other == std::optional(!both))
    return !both;
  return one && other ? std::optional(both) : std::nullopt;
}

bool liftComparisons(ModuleContext &module, llvm::Loop &loop,
                     llvm::DominatorTree &dominators, llvm::LoopInfo &loops,
                     llvm::ScalarEvolution &evolution) {
  if (!copyable(loop))
    return false;
  Comparisons found(loop, evolution, dominators);
  if (!found.find())
    return false;
  // Too short, for certain, to run the version without them.
  if (const auto *constant = llvm::dyn_cast<llvm::SCEVConstant>(found.count);
      constant != nullptr && constant->getAPInt().ult(MinTrip - 1))
    return false;
  llvm::BasicBlock *check = loop.getLoopPreheader();
  llvm::Value *enough = nullptr;
  {
    llvm::SCEVExpander expander(evolution, "weavec.trip");
    llvm::Instruction *before = check->getTerminator();
    llvm::Value *taken =
        expander.expandCodeFor(found.count, module.i64, before);
    enough = llvm::IRBuilder<>(before).CreateICmpUGE(
        taken, llvm::ConstantInt::get(module.i64, MinTrip - 1));
  }
  llvm::BasicBlock *test =
      llvm::SplitBlock(check, check->getTerminator(), &dominators, &loops,
                       nullptr, "weavec.compares");
  llvm::Value *answer = nullptr;
  {
    Questions questions(module, evolution, test->getTerminator(), found.count);
    for (const Course &each : found.needs)
      questions.staysInside(each);
    for (const Compared &each : found.ends)
      questions.holds(each);
    for (const Compared &each : found.compared)
      questions.holds(each);
    answer = questions.all();
  }
  llvm::ValueToValueMapTy map;
  llvm::SmallVector<llvm::BasicBlock *, 16> blocks;
  copyLoop(loop, enough, test, answer, map, blocks, dominators, loops);
  // The copy's comparisons stay; those of the original hold.
  for (const Compared &each : found.compared)
    each.use->set(llvm::ConstantInt::getBool(module.context, !each.negated));
  for (llvm::CondBrInst *branch : found.branches) {
    const unsigned in = loop.contains(branch->getSuccessor(0)) ? 0 : 1;
    if (settled(branch->getCondition()) != std::optional(in == 0))
      continue;
    branch->getSuccessor(1 - in)->removePredecessor(branch->getParent());
    llvm::IRBuilder<>(branch).CreateBr(branch->getSuccessor(in));
    branch->eraseFromParent();
  }
  evolution.forgetLoop(&loop);
  dominators.recalculate(*check->getParent());
  return true;
}

} // namespace weavec::frontend::guard
