# This library is free software; you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation; either version 3 of the License, or
# (at your option) any later version.
#
# This library is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
# General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this library; if not, see <http://www.gnu.org/licenses/>.

"""
Tests for koskari.compile reset and shift special forms.

reset establishes a prompt; shift captures the continuation and runs a
handler above the prompt; the handler's return is the reset's value.
"""

import gc
import sys

import pytest

from koskari.exceptions import KoskariPromptNotFound, KoskariPromptUnreachable
from koskari.lib import DelimitedContinuation, ParamRef, values
from koskari.module import load_module_source_async, new_module
from tests.dis.dis import dis

from . import SpecialsTestCase


pytestmark = pytest.mark.phase_specials


class TestResetShiftSpecials(SpecialsTestCase):

    async def test_reset_shift_invoke(self):
        """
        (reset (+ 1 (shift k (call k 5)))) => 6
        """

        add_fn = lambda a, b: a + b
        src_str = """
        (reset (+ 1 (shift k (call k 5))))
        """
        expr, mod = self.compile_expr(src_str, **{'+': add_fn})
        result = await expr()
        self.assertEqual(result, 6)


    async def test_shift_continuation_packs_arguments_like_return(self):
        """
        A delimited continuation packs its arguments as return does: None,
        the one argument, a tuple, or a values instance when keywords are
        present
        """

        cases = [
            ("(reset (shift k (k)))", None),
            ("(reset (shift k (k 5)))", 5),
            ("(reset (shift k (k 5 6)))", (5, 6)),
        ]
        for src_str, expected in cases:
            expr, mod = self.compile_expr(src_str)
            self.assertEqual(await expr(), expected, src_str)

        expr, mod = self.compile_expr("(reset (shift k (k 5 x: 6)))")
        result = await expr()
        self.assertIsInstance(result, values)
        self.assertEqual(tuple(result), (5,))
        self.assertEqual(result["x"], 6)


    async def test_dropped_continuation_is_untracked_during_teardown(self):
        """
        Releasing a captured continuation runs the teardown of what it
        holds; by then the continuation has left the collector's lists,
        so nothing that runs during teardown can reach the dying object
        """

        seen = []
        dying = []

        class Sentinel:
            def __del__(self):
                seen.extend(
                    o for o in gc.get_objects() if id(o) in dying)

        # the sentinel is stored on the captured operand stack, and k is
        # bound only in the module namespace, so the continuation dies
        # by refcount rather than by cycle collection
        src = "(var k (reset (#tuple (call make_sentinel) (shift k k))))"
        module = new_module("cont_teardown")
        vars(module)["__file__"] = "<cont_teardown>"
        vars(module)["make_sentinel"] = Sentinel
        await load_module_source_async(module, src, layout=False)

        cont = vars(module)["k"]
        self.assertIsInstance(cont, DelimitedContinuation)
        del vars(module)["k"]
        # sole owner: from 3.14 the call argument no longer adds a count
        expected = 1 if sys.version_info >= (3, 14) else 2
        self.assertEqual(sys.getrefcount(cont), expected)

        dying.append(id(cont))
        del cont
        self.assertEqual(seen, [])


    async def test_reset_shift_return_cont(self):
        """
        (reset (shift k k)) => continuation
        """

        src_str = """
        (reset (shift k k))
        """
        expr, mod = self.compile_expr(src_str)
        cont = await expr()
        self.assertIsNotNone(cont)
        self.assertTrue(callable(cont))


    async def test_shift_stores_and_invokes(self):
        """
        reset returns k via (shift k k); store in outer scope, then invoke k(42)
        """

        src_str = """
        (begin
          (setq k (reset (shift k k)))
          (call k 42))
        """
        expr, mod = self.compile_expr(src_str)
        result = await expr()
        self.assertEqual(result, 42)


    async def test_delimited_param_reset_shift_no_let(self):
        """
        parameterize + reset + shift without let. Continuation resumes add(10)
        = 10 + 100 = 110.
        """

        def add(a):
            return a + ParamRef('amt', 0).deref()

        src_str = """
        (parameterize [[amt 100]]
          (reset
            (add (shift k (call k 10)))))
        """

        expr, mod = self.compile_expr(src_str, add=add)

        result = await expr()
        self.assertEqual(result, 110)


    async def test_delimited_param_first_branch_only(self):
        """
        First branch only: parameterize amt=100, reset, shift stores k and
        invokes k(10). Continuation resumes add(10) = 10 + 100 = 110.
        """

        def add(a):
            return a + ParamRef('amt', 0).deref()

        src_str = """
        (let [[stolen 0]]
          (parameterize [[amt 100]]
            (reset
              (add (shift k (setq stolen k) (call k 10))))))
        """

        expr, mod = self.compile_expr(src_str, add=add)

        result = await expr()
        self.assertEqual(result, 110)


    async def test_delimited_let_reset_shift_no_param(self):
        """
        let + reset + shift without parameterize. Sanity check.
        """

        def add(a, b):
            print("add", a, b)
            return a + b

        src_str = """
        (let [[stolen 0]]
          (reset
            (add 1 (shift k (setq stolen k) (call k 10)))))
        """

        expr, mod = self.compile_expr(src_str, add=add)
        dis(expr.code)

        result = await expr()
        self.assertEqual(result, 11)


    async def test_delimited_param_outside_reset_not_captured(self):
        """
        Param outside reset is not captured; stolen k invoked in different
        param scope sees that scope's amt. Expected: (110, 209).

        First seq branch: parameterize amt=100, reset body runs. shift captures
        k, stores it in stolen, invokes k(10). Continuation resumes: add(10)
        = 10 + amt = 10 + 100 = 110.

        Second seq branch: parameterize amt=200, invoke stolen(9). The
        parameterize around the reset is outside the continuation, so the
        resumed region reads the application site's amt: add(9) = 9 + 200
        = 209.
        """

        def seq(*args):
            return args

        def add(a):
            return a + ParamRef('amt', 0).deref()

        src_str = """
        (parameterize [[amt 100]]
          (let [[stolen 0]]
            (call seq None
              (call add 1)
              (reset
                (call add (shift k (setq stolen k) (call k 10))))
              (parameterize [[amt 200]]
                (call stolen 9))
              (call add 2)
            )))
        """

        expr, mod = self.compile_expr(src_str, add=add, seq=seq)
        # dis(expr.code)

        self.assertIs(vars(mod).resolve("add"), add)
        self.assertIs(vars(mod).resolve("seq"), seq)

        result = await expr()
        self.assertEqual(result, (None, 101, 110, 209, 102))


    async def test_dyn_wind_around_shift_captures_in_place(self):
        """
        A shift inside a dyn-wind captures k and its abort leaves the
        dyn-wind; the handler's return, k, is the reset's value
        """

        src_str = """
        (reset
          (dyn-wind
            (begin)
            (shift k k)
            nil))
        """
        expr, mod = self.compile_expr(src_str)
        result = await expr()
        self.assertIsInstance(result, DelimitedContinuation)


    async def test_dyn_wind_around_shift_invoke_after_capture(self):
        """
        Remote delimited invoke with dyn-wind wrapping shift delivers the
        injected value to the call site. Thunk lifecycle is covered by
        test_dyn_wind_thunk_count_remote_invoke.
        """

        src_str = """
        (let [[captured nil]]
          (begin
            (setq captured
              (reset
                (dyn-wind
                  (begin)
                  (shift k k)
                  nil)))
            (call captured 5)))
        """
        expr, mod = self.compile_expr(src_str)
        result = await expr()
        self.assertEqual(result, 5)


    async def test_dyn_wind_around_shift_invoke_inside_shift_body(self):
        """
        In-shift delimited invoke with dyn-wind wrapping shift delivers the
        injected value to the call site. Thunk lifecycle is covered by
        test_dyn_wind_thunk_count_invoke_inside_shift_body.
        """

        src_str = """
        (reset
          (dyn-wind
            (begin)
            (shift k (call k 5))
            nil))
        """
        expr, mod = self.compile_expr(src_str)
        result = await expr()
        self.assertEqual(result, 5)


    async def test_dyn_wind_thunk_count_invoke_inside_shift_body(self):
        """
        (reset (dyn-wind before (shift k (call k 5)) after)) returns 5.
        The shift aborts to the reset before its handler runs, leaving
        the dyn-wind, and the invoke in the handler enters a copy of it:
        one [before, after] for the abort and one for the invoke.
        """

        events = []

        def rec(tag):
            events.append(tag)
            return None

        src_str = """
        (reset
          (dyn-wind
            (rec "before")
            (shift k (call k 5))
            (rec "after")))
        """
        expr, mod = self.compile_expr(src_str, rec=rec)
        result = await expr()
        self.assertEqual(result, 5)
        self.assertEqual(events, ["before", "after", "before", "after"])


    async def test_dyn_wind_thunk_count_remote_invoke(self):
        """
        Remote invoke (reset finished before call) enters the attached
        copy's dyn-wind once: [before, after] for the body and the abort,
        then one [before, after] around the invoke
        """

        events = []

        def rec(tag):
            events.append(tag)
            return None

        src_str = """
        (let [[captured nil]]
          (begin
            (setq captured
              (reset
                (dyn-wind
                  (rec "before")
                  (shift k k)
                  (rec "after"))))
            (call captured 5)))
        """
        expr, mod = self.compile_expr(src_str, rec=rec)
        result = await expr()
        self.assertEqual(result, 5)
        self.assertEqual(events, ["before", "after", "before", "after"])


    async def test_remote_invoke_after_thunk_with_frame(self):
        """
        a remote invoke whose slice completes through a dyn-wind after
        thunk that installs a frame delivers the value once the thunk
        returns
        """

        events = []

        def rec(tag):
            events.append(tag)
            return None

        src_str = """
        (let [[captured nil]
              [helper (lambda [] (rec "after"))]]
          (begin
            (setq captured
              (reset
                (dyn-wind
                  (rec "before")
                  (shift k k)
                  (call helper))))
            (call captured 5)))
        """
        expr, mod = self.compile_expr(src_str, rec=rec)
        result = await expr()
        self.assertEqual(result, 5)
        self.assertEqual(events, ["before", "after", "before", "after"])


    async def test_param_in_caller_frame_uses_invoke_scope(self):
        """
        A parameterize established in a caller frame outside the reset's
        owning frame is not captured by the bounded template: remote invoke
        resolves it from the invoke-time dynamic environment (here amt=200,
        so 7 + 200 = 207). A param between the prompt and its owning frame
        is outside the reset too
        (test_delimited_param_outside_reset_not_captured).
        """

        def add(a):
            return a + ParamRef('amt', 0).deref()

        src_str = """
        (let [[captured nil]]
          (begin
            (parameterize [[amt 100]]
              (setq captured
                (call
                  (lambda []
                    (reset (add (shift k k)))))))
            (parameterize [[amt 200]]
              (call captured 7))))
        """
        expr, mod = self.compile_expr(src_str, add=add)
        result = await expr()
        self.assertEqual(result, 207)


    async def test_call_cc_from_an_attached_copy_returns_below_its_delim(self):
        """
        A full continuation captured inside an attached delimited copy holds
        that copy's prompt and the invoke site's frame below it. Applied
        after the copy has returned, it attaches the copy again, and the
        copy's body returns its value once more to the frame below the
        prompt, at the first invoke site: 1 + 10 the first time, 1 + 100
        the second
        """

        calls = []

        def fewer(seq, n):
            # a wrong return would re-run the application without end
            calls.append(list(seq))
            if len(calls) > 4:
                raise AssertionError(f"re-entered without end: {calls}")
            return len(seq) < n

        src_str = """
        (let [[captured nil] [saved nil] [seen #[]]]
          (begin
            (setq captured
              (reset
                (+ 1 (begin (shift k k)
                            (let/cc c (setq saved c) 10)))))
            (seen.append (call captured 0))
            (cond ((fewer seen 2) (call saved 100)) (else: nil))
            seen))
        """
        expr, mod = self.compile_expr(src_str, fewer=fewer)
        result = await expr()
        self.assertEqual(result, [11, 101])


    async def test_wind_outside_reset_same_frame_not_reentered(self):
        """
        A dyn-wind around the reset, in the reset's own frame, is outside
        the continuation: a later application runs neither thunk again
        """

        events = []

        def rec(tag):
            events.append(tag)
            return None

        src_str = """
        (let [[captured nil]]
          (begin
            (dyn-wind
              (rec "before")
              (setq captured (reset (+ 1 (shift k k))))
              (rec "after"))
            (call captured 5)))
        """
        expr, mod = self.compile_expr(src_str, rec=rec)
        result = await expr()
        self.assertEqual(result, 6)
        self.assertEqual(events, ["before", "after"])


    async def test_try_outside_reset_same_frame_not_reentered(self):
        """
        A try around the reset, in the reset's own frame, is outside the
        continuation: a raise in a later application reaches the
        application site, not that try's handler
        """

        def boom():
            raise ValueError("boom")

        src_str = """
        (let [[captured nil]]
          (begin
            (try
              (setq captured (reset (begin (shift k k) (boom))))
              ((e ValueError) "handled"))
            (call captured 5)))
        """
        expr, mod = self.compile_expr(
            src_str, boom=boom, ValueError=ValueError)
        with self.assertRaises(ValueError):
            await expr()


    async def test_let_around_reset_read_by_remote_application(self):
        """
        A let around the reset, in the reset's own frame, binds names the
        region reads after it resumes: a later application still sees them
        """

        src_str = """
        (let [[captured nil]]
          (begin
            (let [[x 7]]
              (setq captured (reset (+ (shift k k) x))))
            (call captured 5)))
        """
        expr, mod = self.compile_expr(src_str)
        result = await expr()
        self.assertEqual(result, 12)


    async def test_dyn_wind_thunk_count_invoke_in_deeper_frame(self):
        """
        Same two lifecycles as
        test_dyn_wind_thunk_count_invoke_inside_shift_body, with the
        in-shift invoke happening in a deeper frame (k passed to and
        called from a lambda inside the shift body)
        """

        events = []

        def rec(tag):
            events.append(tag)
            return None

        src_str = """
        (reset
          (dyn-wind
            (rec "before")
            (shift k
              (call (lambda [f] (call f 5)) k))
            (rec "after")))
        """
        expr, mod = self.compile_expr(src_str, rec=rec)
        result = await expr()
        self.assertEqual(result, 5)
        self.assertEqual(events, ["before", "after", "before", "after"])


    async def test_dyn_wind_thunk_count_multishot_in_shift(self):
        """
        Multi-shot in-shift invoke: the abort to the reset leaves the
        dyn-wind once, and each invoke attaches its own copy of the captured
        region and gets one before/after pair: three pairs in all, and
        add(3, 4) = 7 flows out of the reset.
        """

        events = []

        def rec(tag):
            events.append(tag)
            return None

        def add(a, b):
            return a + b

        src_str = """
        (reset
          (dyn-wind
            (rec "before")
            (shift k
              (add (call k 3) (call k 4)))
            (rec "after")))
        """
        expr, mod = self.compile_expr(src_str, rec=rec, add=add)
        result = await expr()
        self.assertEqual(result, 7)
        self.assertEqual(
            events,
            ["before", "after", "before", "after", "before", "after"])


    async def test_recursive_invoke_in_slice_path(self):
        """
        Recursive delimited invoke: the handler stashes k in a binding of
        the enclosing let and the slice conditionally re-invokes it, so k
        runs in the path of k. Recursion is permitted and structurally
        safe, one template instance per level. Levels unwind
        independently: guard sees 0, 1, 2, 3 and every level returns the
        base value 3.
        """

        events = []

        def lt(a, b):
            events.append(a)
            return a < b

        def inc(n):
            return n + 1

        src_str = """
        (let [[g nil]]
          (reset
            (begin
              (var n
                (shift k
                  (begin
                    (setq g k)
                    (call k 0))))
              (cond
                [(lt n 3) (call g (inc n))]
                [else: n]))))
        """
        expr, mod = self.compile_expr(src_str, lt=lt, inc=inc)
        result = await expr()
        self.assertEqual(result, 3)
        self.assertEqual(events, [0, 1, 2, 3])


    async def test_inplace_slice_exception_caught_at_invoke_site(self):
        """
        An exception raised inside the copy the handler's invoke attaches
        propagates to the invoke call site, where the enclosing try in the
        shift body catches it.
        """

        def boom(v):
            raise ValueError("slice-boom")

        src_str = """
        (reset
          (boom
            (shift k
              (try
                (call k 5)
                ([ValueError] "caught")))))
        """
        expr, mod = self.compile_expr(
            src_str, boom=boom, ValueError=ValueError)
        result = await expr()
        self.assertEqual(result, "caught")


    async def test_inplace_slice_raise_runs_after_thunk(self):
        """
        The shift's abort leaves the dyn-wind once. When the slice the
        handler then invokes raises, the after thunk of its copy of the
        dyn-wind runs once during the raise unwind, before the exception
        reaches the invoke-site handler.
        """

        events = []

        def rec(tag):
            events.append(tag)
            return None

        def boom(v):
            raise ValueError("slice-boom")

        src_str = """
        (reset
          (dyn-wind
            (rec "before")
            (boom
              (shift k
                (try
                  (call k 5)
                  ([ValueError] "caught"))))
            (rec "after")))
        """
        expr, mod = self.compile_expr(
            src_str, rec=rec, boom=boom, ValueError=ValueError)
        result = await expr()
        self.assertEqual(result, "caught")
        self.assertEqual(events, ["before", "after", "before", "after"])


    async def test_remote_invoke_slice_exception_propagates(self):
        """
        An exception raised by the continuation slice during a remote invoke
        routes to the invoke call site, where the enclosing try catches it
        and this test returns "caught".
        """

        def boom(v):
            raise ValueError("slice-boom")

        src_str = """
        (let [[captured nil]]
          (begin
            (setq captured
              (reset (boom (shift k k))))
            (try
              (call captured 5)
              ([ValueError] "caught"))))
        """
        expr, mod = self.compile_expr(
            src_str, boom=boom, ValueError=ValueError)
        result = await expr()
        self.assertEqual(result, "caught")


    async def test_remote_invoke_with_enter_exit_count(self):
        """
        A with wrapping shift under a remote invoke sees a single
        [enter, exit] lifecycle on the manager.
        """

        events = []

        class Mgr:

            def __enter__(self):
                events.append("enter")
                return self

            def __exit__(self, typ, val, tb):
                events.append("exit")
                return False

        src_str = """
        (let [[captured nil]]
          (begin
            (setq captured
              (reset
                (with [(call make_mgr)]
                  (shift k k))))
            (call captured 5)))
        """
        expr, mod = self.compile_expr(src_str, make_mgr=Mgr)
        result = await expr()
        self.assertEqual(result, 5)
        self.assertEqual(events, ["enter", "exit"])


class TestShiftCaptureErrors(SpecialsTestCase):

    async def test_shift_without_reset_raises_prompt_not_found(self):
        """
        shift with no enclosing reset raises KoskariPromptNotFound
        carrying the sought prompt tag and the operation name
        """

        src_str = """
        (shift k (call k 1))
        """
        expr, mod = self.compile_expr(src_str)
        with self.assertRaises(KoskariPromptNotFound) as caught:
            await expr()
        self.assertIsNone(caught.exception.tag)
        self.assertEqual(caught.exception.operation, "shift")

    async def test_shift_inside_enter_refuses_with_message(self):
        """
        a shift from inside a Koskari __enter__ keeps a with node whose
        enter is in flight; the shift is taken, and its continuation
        refuses with a message where it is applied
        """

        enter_expr, _ = self.compile_expr("(lambda [self] (shift k k))")
        enter_fn = await enter_expr()

        class Mgr:

            __enter__ = enter_fn

            def __exit__(self, typ, val, tb):
                return False

        src_str = """
        (let [[captured nil]]
          (begin
            (setq captured
              (reset
                (with [(call make_mgr)] 1)))
            (call log "shifted")
            (call captured 9)))
        """
        log = []
        expr, mod = self.compile_expr(
            src_str, make_mgr=Mgr, log=log.append)
        with self.assertRaises(KoskariPromptUnreachable) as caught:
            await expr()
        self.assertEqual(log, ["shifted"])
        self.assertIn("in flight", str(caught.exception))
        self.assertEqual("enter", caught.exception.boundary)
        self.assertEqual("apply", caught.exception.operation)


    async def test_shift_across_generator_raises_prompt_unreachable(self):
        """
        A reset exists outside the generator, but the shift inside the
        generator body cannot capture across the generator boundary:
        KoskariPromptUnreachable, naming the boundary
        """

        src_str = """
        (reset
          (begin
            (var g
              (call
                (lambda [] (yield (shift k 1)))))
            (next g)))
        """
        expr, mod = self.compile_expr(src_str)
        with self.assertRaises(KoskariPromptUnreachable) as caught:
            await expr()
        self.assertEqual(caught.exception.boundary, "generator")
        self.assertEqual(caught.exception.operation, "shift")
        self.assertIsNone(caught.exception.tag)


class TestTaggedResetShift(SpecialsTestCase):
    """
    reset-at and shift-at take an evaluated tag. A shift-at captures up
    to the nearest reset-at carrying the same object, crossing resets
    of other tags, which become part of the continuation. None is the
    default tag, the one reset and shift use.
    """

    async def test_shift_at_finds_its_reset_at(self):
        src_str = """
        (reset-at tag (+ 1 (shift-at tag k (call k 5))))
        """
        expr, mod = self.compile_expr(src_str, tag=object())
        self.assertEqual(await expr(), 6)


    async def test_shift_at_crosses_a_reset_of_another_tag(self):
        """
        k = (lambda [v] (reset-at a (+ 100 (reset-at b (+ 10 v))))), so
        (k 1) is 111, and that is the value of the outer reset-at
        """

        src_str = """
        (reset-at a
          (+ 100 (reset-at b (+ 10 (shift-at a k (call k 1))))))
        """
        expr, mod = self.compile_expr(src_str, a=object(), b=object())
        self.assertEqual(await expr(), 111)


    async def test_shift_at_crosses_a_plain_reset(self):
        src_str = """
        (reset-at a
          (+ 100 (reset (+ 10 (shift-at a k (call k 1))))))
        """
        expr, mod = self.compile_expr(src_str, a=object())
        self.assertEqual(await expr(), 111)


    async def test_plain_shift_stops_at_the_plain_reset(self):
        """
        the shift seeks the default tag and is delimited by the inner
        reset: its handler's value 7 replaces that reset only
        """

        src_str = """
        (reset-at a
          (+ 100 (reset (+ 10 (shift k 7)))))
        """
        expr, mod = self.compile_expr(src_str, a=object())
        self.assertEqual(await expr(), 107)


    async def test_none_is_the_default_tag(self):
        src_str = """
        (+ (reset-at None (+ 1 (shift k (call k 5))))
           (reset (+ 1 (shift-at None k (call k 50)))))
        """
        expr, mod = self.compile_expr(src_str)
        self.assertEqual(await expr(), 57)


    async def test_tags_match_by_identity(self):
        """
        two equal lists are two tags: the shift-at finds no reset-at
        and the failure carries the tag it sought
        """

        seek = [1]
        src_str = """
        (reset-at held (+ 1 (shift-at seek k (call k 5))))
        """
        expr, mod = self.compile_expr(src_str, held=[1], seek=seek)
        with self.assertRaises(KoskariPromptNotFound) as caught:
            await expr()
        self.assertIs(caught.exception.tag, seek)
        self.assertEqual(caught.exception.operation, "shift")


    async def test_prompt_not_found_names_the_forms(self):
        """
        the failure's message names the forms written: a shift-at with a
        tag has no reset-at carrying it, a plain shift no reset
        """

        tagged, _ = self.compile_expr(
            "(+ 1 (shift-at seek k (call k 5)))", seek=object())
        with self.assertRaises(KoskariPromptNotFound) as caught:
            await tagged()
        self.assertEqual(
            "shift-at has no enclosing reset-at carrying its tag",
            str(caught.exception))

        plain, _ = self.compile_expr("(+ 1 (shift k (call k 5)))")
        with self.assertRaises(KoskariPromptNotFound) as caught:
            await plain()
        self.assertEqual(
            "shift has no enclosing reset", str(caught.exception))


    async def test_tag_expression_is_evaluated_once_per_form(self):
        calls = []

        def make(name):
            calls.append(name)
            return tags[name]

        tags = {"a": object()}
        src_str = """
        (reset-at (make "a") (+ 1 (shift-at (make "a") k (call k 5))))
        """
        expr, mod = self.compile_expr(src_str, make=make)
        self.assertEqual(await expr(), 6)
        self.assertEqual(calls, ["a", "a"])


class TestDelimitedReturnAcrossLeave(SpecialsTestCase):
    """
    A shift whose abort meets an after thunk inside an attached copy
    waits on the wind and calls its handler once the thunk returns; the
    handler's value ends the copy's prompt and is delivered at the
    invoke site inside the evaluator, never surfacing at the boundary as
    a bare result. Each shift aborts
    to its reset and leaves the dyn-wind on the way: the first leaves
    the original, the second leaves the copy the invoke entered, so the
    after thunk runs twice.
    """

    async def test_second_shift_value_reaches_first_invoke_site(self):
        src_str = """
        (reset
          (dyn-wind
            None
            (+ (shift k (call k 1)) (shift k2 10))
            (call record "cleanup")))
        """
        log = []
        expr, mod = self.compile_expr(src_str, record=log.append)
        result = await expr()
        self.assertEqual(result, 10)
        self.assertEqual(log, ["cleanup", "cleanup"])


# The end.
