# This library is free software; you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation; either version 3 of the License, or
# (at your option) any later version.
#
# This library is distributed in the hope that it will be useful, but
# WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
# General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this library; if not, see <http://www.gnu.org/licenses/>.


"""
tests.reproducers.test_capture_across_steps

A call/cc capture across a step in flight, and where it is applied

A continuation captured inside a generator, a yield-from delegate or
the function of a transform holds the step it was captured in. Applied
in that step, in a later one, from the consumer or from another
context, it puts the generator's span and every frame that has run
since back at the capture point. The iterators themselves are not put
back: a source goes on from where it is.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

import asyncio
import os
import unittest

import pytest

from koskari.cli.host import run_file_async
from koskari.lib import demand_call
from koskari.module import new_module


pytestmark = pytest.mark.phase_reproducers

_SCRIPT = os.path.join(
    os.path.dirname(__file__), 'scripts', 'capture_across_steps.ki')

_DEAD = [
    "KoskariContinuationDead",
    "continuation target context is no longer alive"]


def pycall(fn, *args):
    """
    Call a Koskari function from Python, on an evaluation of its own
    """

    return demand_call(fn, *args)


async def step_then_aclose(g):
    """
    Step g once from Python and close it, answering what each gave
    """

    out = []
    try:
        out.append(await g.__anext__())
        await g.aclose()
        out.append("closed")
    except BaseException as e:
        out.append([type(e).__name__, str(e)])
    return out


def step_suspend_close(g):
    """
    Step g from Python to its first await and close the step there,
    answering what each gave. A step that yields instead is followed by
    a close of g.
    """

    out = []
    try:
        aw = g.__anext__()
        aw.send(None)
        out.append("suspended")
        aw.close()
        out.append("closed")
    except StopIteration as e:
        out.append(e.value)
        try:
            g.aclose().send(None)
        except StopIteration:
            out.append("closed")
        except BaseException as e:
            out.append([type(e).__name__, str(e)])
    except BaseException as e:
        out.append([type(e).__name__, str(e)])
    return out


class CaptureAcrossSteps(unittest.IsolatedAsyncioTestCase):

    async def load(self):
        mod = new_module('tests.reproducers.capture_across_steps')
        await run_file_async(mod, _SCRIPT)
        ns = vars(mod)
        ns['pycall'] = pycall
        ns['step_then_aclose'] = step_then_aclose
        ns['step_suspend_close'] = step_suspend_close
        return ns


class TestGeneratorCapture(CaptureAcrossSteps):
    """
    A continuation captured inside a generator a Koskari frame steps
    """

    async def test_applied_in_the_step_that_captured_it(self):
        ns = await self.load()
        self.assertEqual(
            await ns['same-step'](),
            [[0, 1, 2], [2, "end"]])


    async def test_applied_in_a_later_step(self):
        ns = await self.load()
        self.assertEqual(
            await ns['later-step-for-each'](),
            [[["first", 0], ["first", 1]],
             [["a", 0], ["a", 1], ["b", 1]]])


    async def test_the_frame_beneath_goes_back_to_the_capture(self):
        # the consumer was at its second next when the continuation
        # was applied, and takes the copy's yield at its first
        ns = await self.load()
        self.assertEqual(
            await ns['later-step-two-nexts'](),
            [["a", 1], ["b", 1], [["first", 0], ["first", 1]], []])


    async def test_applied_in_a_step_another_frame_made(self):
        ns = await self.load()
        self.assertEqual(
            await ns['later-step-other-frame'](),
            [["a", 1], ["b", 1], [["first", 0], ["first", 1]], []])


    async def test_applied_in_a_step_another_frame_at_its_depth_made(self):
        ns = await self.load()
        self.assertEqual(
            await ns['later-step-same-depth'](),
            [["a", 1], ["b", 1], [["first", 0], ["first", 1]], []])


    async def test_applied_in_a_step_made_from_deeper(self):
        ns = await self.load()
        self.assertEqual(
            await ns['later-step-deeper'](),
            [["a", 1], ["b", 1], [["first", 0], ["first", 1]], []])


    async def test_applied_in_a_step_made_inside_a_try(self):
        # the try the second step was made in is left; the frame goes
        # back to its first next and enters the try afresh
        ns = await self.load()
        self.assertEqual(
            await ns['later-step-in-a-try'](),
            [[["a", 0], ["a", 1], ["b", 1]],
             [["first", 0], ["first", 1]], []])


    async def test_applied_after_a_first_step_made_inside_a_try(self):
        ns = await self.load()
        self.assertEqual(
            await ns['first-step-in-a-try'](),
            [[["a", 0], ["a", 1], ["b", 1]],
             [["first", 0], ["first", 1]], []])


    async def test_applied_in_a_step_made_inside_a_loop(self):
        # the loop is left; the frame goes back to its first next, and
        # the loop it enters again finds its body already run
        ns = await self.load()
        self.assertEqual(
            await ns['later-step-in-a-loop'](),
            [[["a", 0], ["a", 1]],
             [["first", 0], ["first", 1]], [["b", 1]]])


    async def test_applied_after_a_first_step_made_inside_a_loop(self):
        ns = await self.load()
        self.assertEqual(
            await ns['first-step-in-a-loop'](),
            [[["a", 0], ["a", 1], ["b", 1]],
             [["first", 0], ["first", 1]], []])


    async def test_applied_from_the_consumer_while_resting(self):
        ns = await self.load()
        self.assertEqual(
            await ns['from-consumer-resting'](),
            [["a", 5], ["b", 5], [], ["start"]])


    async def test_applied_from_the_consumer_when_finished(self):
        ns = await self.load()
        self.assertEqual(
            await ns['from-consumer-finished'](),
            [[["a", 0], ["b", 0], ["a", 7], ["b", 7]], ["start"]])


    async def test_applied_from_another_context(self):
        ns = await self.load()
        self.assertEqual(
            await ns['from-another-context'](),
            [["a", 1]])


    async def test_freed_unapplied(self):
        ns = await self.load()
        self.assertEqual(
            await ns['freed-unapplied'](),
            [[["a", 0], ["b", 0]], ["start"]])


    async def test_a_collecting_form_keeps_its_partial_list(self):
        ns = await self.load()
        self.assertEqual(
            await ns['splat-over-generator'](),
            [0, ["a", 7], ["b", 7]])


    async def test_refused_while_the_generator_steps_elsewhere(self):
        # the holder coroutine stepped the generator on its own chain
        # and holds the continuation; Python then steps the generator,
        # and that step resumes the holder, which applies it
        ns = await self.load()
        box = []
        log = []
        fut = asyncio.get_running_loop().create_future()
        gen = ns['gen-busy'](box, log)
        coro = ns['holder'](gen, box, fut)
        waiting = coro.send(None)

        def resume_holder():
            fut.set_result(None)
            coro.send(None)

        ns['resume_holder'] = resume_holder
        self.assertIs(waiting, fut)
        self.assertEqual(next(iter(gen)), ["b", 0])
        self.assertEqual(
            log,
            [["RuntimeError", "async generator already being iterated"]])


class TestPythonSteppedGenerator(CaptureAcrossSteps):
    """
    A continuation captured in a step of a generator that Python made
    """

    async def test_applied_in_the_step_that_captured_it(self):
        ns = await self.load()
        self.assertEqual(
            await ns['python-stepped-same-step'](),
            [[2, "end"], [0, 1, 2]])


    async def test_dead_in_a_later_step(self):
        ns = await self.load()
        self.assertEqual(
            await ns['python-stepped-later-step'](),
            [[["a", 0], ["b", 0]], [_DEAD]])


    async def test_dead_once_the_generator_finished(self):
        ns = await self.load()
        self.assertEqual(
            await ns['python-stepped-finished'](),
            [[["a", 0], ["b", 0]], _DEAD])


    async def test_dead_after_a_close_it_ignored(self):
        # the close yields; the first continuation reopens the
        # generator, and its next step from Python applies the one
        # captured in the close
        ns = await self.load()
        self.assertEqual(
            await ns['python-close-ignored'](),
            [["a", 0], ["finally", 0, 0],
             [["b", 0],
              ["RuntimeError", "async generator ignored GeneratorExit"]],
             ["a", 1], _DEAD, ["finally", 1, 0], [["b", 1], "closed"]])


    async def test_dead_after_a_close_of_its_awaiting_step(self):
        ns = await self.load()
        self.assertEqual(
            await ns['python-abandon-ignored'](),
            [["a", 0], ["finally", 0, 0],
             ["suspended",
              ["RuntimeError", "async generator ignored GeneratorExit"]],
             ["a", 1], _DEAD, ["finally", 1, 0], [["b", 1], "closed"]])


class TestYieldFromCapture(CaptureAcrossSteps):
    """
    A continuation captured inside a yield-from delegate, or in the
    delegating generator
    """

    async def test_applied_from_the_consumer(self):
        ns = await self.load()
        self.assertEqual(
            await ns['yield-from-from-consumer'](),
            [[["a", 0], ["b", 0], "outer-end",
              ["a", 7], ["b", 7], "outer-end"],
             ["outer", "start"]])


    async def test_applied_in_a_later_step_of_the_delegate(self):
        ns = await self.load()
        self.assertEqual(
            await ns['yield-from-later-step'](),
            [[["first", 0], ["first", 1]],
             [["a", 0], ["a", 1], ["b", 1]]])


    async def test_a_freed_resting_span_closes_no_delegate(self):
        ns = await self.load()
        self.assertEqual(
            await ns['resting-delegate-not-closed'](),
            ["i2", [], [["outer", 0], ["outer", 1], "inner finally"]])


class TestTransformCapture(CaptureAcrossSteps):
    """
    A continuation captured inside the function of a transform, or in
    a generator that feeds one
    """

    async def test_map_puts_the_consumer_frame_back(self):
        ns = await self.load()
        self.assertEqual(
            await ns['map-consumer-restored'](),
            [100, 3, [4]])


    async def test_filter_step_frame_keeps_its_element(self):
        ns = await self.load()
        self.assertEqual(
            await ns['filter-over-list'](),
            [1, 2, 3, 2, 4])


    async def test_map_over_a_generator(self):
        ns = await self.load()
        self.assertEqual(
            await ns['map-over-generator'](),
            [1, 2, 20, 4])


    async def test_a_generator_that_feeds_a_map(self):
        ns = await self.load()
        self.assertEqual(
            await ns['generator-feeds-map'](),
            [["m", ["a", 0]], ["m", ["b", 0]],
             ["m", ["a", 7]], ["m", ["b", 7]]])


    async def test_zip_keeps_the_row_it_was_filling(self):
        ns = await self.load()
        self.assertEqual(
            await ns['zip-row-restored'](),
            [["p", ["a", 0]], ["q", ["b", 0]],
             ["p", ["a", 7]], ["r", ["b", 7]]])


    async def test_batched_keeps_the_batch_it_was_filling(self):
        ns = await self.load()
        self.assertEqual(
            await ns['batched-partial-restored'](),
            [["x", ["y", 0]], ["z"], ["x", ["y", 7]]])


    async def test_map_keeps_the_arguments_it_was_filling(self):
        ns = await self.load()
        self.assertEqual(
            await ns['map-row-restored'](),
            [["p", "x"], ["q", ["y", 0]], ["r", "z"], ["q", ["y", 7]]])


    async def test_refused_once_the_sources_have_changed(self):
        ns = await self.load()
        self.assertEqual(
            await ns['chain-moved-on'](),
            [["a", 0], ["b", 0], "c",
             "cannot resume a chain step: its sources have changed"])


class TestIterMethodCapture(CaptureAcrossSteps):
    """
    A continuation captured inside a __iter__ that a transform's
    first request of its source runs
    """

    async def test_filter_takes_the_iterator_handed_out_again(self):
        ns = await self.load()
        self.assertEqual(
            await ns['iter-method-under-filter'](),
            [[1, 2, 1, 2, 3], ["iter", "iter"]])


    async def test_a_filter_that_ended_stays_ended(self):
        ns = await self.load()
        self.assertEqual(
            await ns['iter-method-after-the-filter-ended'](),
            [[1, 2, 3, 1], ["iter", "iter"]])


    async def test_zip_keeps_the_row_it_was_filling(self):
        ns = await self.load()
        self.assertEqual(
            await ns['iter-method-under-zip'](),
            [[["a", 1], ["b", 2], ["a", 1], ["c", 2]],
             ["iter", "iter"]])


    async def test_chain_takes_the_iterator_in_place_of_its_source(self):
        ns = await self.load()
        self.assertEqual(
            await ns['iter-method-under-chain'](),
            [["a", 1, 2, 3, "z", 1, 2, 3], ["iter", "iter"]])


class TestRefusedApplication(CaptureAcrossSteps):
    """
    A provider that refuses while a continuation's copy is going on
    the chain
    """

    async def test_a_refusal_is_a_failed_enter(self):
        ns = await self.load()
        self.assertEqual(
            await ns['refusal-between-winds'](),
            [["a", "b", "c"],
             ["outer in", "inner in", "inner out", "outer out",
              "calling", "outer in", "outer out",
              "cannot resume a chain step: its sources have changed"]])


class TestHandledExceptionCapture(CaptureAcrossSteps):
    """
    A continuation captured in an except body, or in a finally body run
    for an exception, is handling that exception again in each copy,
    and gives back what was handled at the application when the copy's
    region ends
    """

    async def test_except_body_handles_its_exception_again(self):
        ns = await self.load()
        self.assertEqual(
            await ns['apply-once'](ns['exc-body']),
            [["handling", "ValueError('boom')", "ValueError('boom')", 0],
             ["back", "None"],
             ["handling", "ValueError('boom')", "ValueError('boom')", 5],
             ["back", "None"]])


    async def test_bare_raise_in_the_copy_raises_it(self):
        ns = await self.load()
        self.assertEqual(
            await ns['apply-once'](ns['exc-bare-raise']),
            [["raised", "ValueError('boom')", 0],
             ["back", "None"],
             ["raised", "ValueError('boom')", 5],
             ["back", "None"]])


    async def test_finally_body_run_for_an_exception(self):
        ns = await self.load()
        self.assertEqual(
            await ns['apply-once'](ns['exc-finally']),
            [["finally", "ValueError('boom')", 0],
             ["caught", "ValueError('boom')"],
             ["back", "None"],
             ["finally", "ValueError('boom')", 5],
             ["caught", "ValueError('boom')"],
             ["back", "None"]])


    async def test_nested_handlers_both_copied(self):
        ns = await self.load()
        self.assertEqual(
            await ns['apply-once'](ns['exc-nested']),
            [["inner", "ValueError('inner')", 0],
             ["outer", "KeyError('outer')", 0],
             ["after", "None"],
             ["back", "None"],
             ["inner", "ValueError('inner')", 5],
             ["outer", "KeyError('outer')", 5],
             ["after", "None"],
             ["back", "None"]])


    async def test_outer_handler_shared_below_the_seam(self):
        ns = await self.load()
        self.assertEqual(
            await ns['exc-shared-outer'](),
            [["inner", "ValueError('inner')", 0],
             ["outer", "KeyError('outer')"],
             ["inner", "ValueError('inner')", 5],
             ["outer", "KeyError('outer')"],
             ["after", "None"]])


    async def test_applied_from_inside_another_handler(self):
        ns = await self.load()
        self.assertEqual(
            await ns['apply-in-handler'](ns['exc-bare-raise']),
            [["raised", "ValueError('boom')", 0],
             ["applier", "TypeError('applier')"],
             ["raised", "ValueError('boom')", 5],
             ["end", "None"]])


    async def test_generator_except_body_applied_while_resting(self):
        ns = await self.load()
        self.assertEqual(
            await ns['exc-in-generator'](),
            [[0, "applying", 7, "b", None],
             [["first", "ValueError('gen')", 0],
              ["consumer", "None"],
              ["first", "ValueError('gen')", 7],
              ["consumer", "None"],
              ["second", "ValueError('gen')", 7],
              ["consumer", "None"],
              ["after", "None"]]])


    async def test_dyn_wind_inside_the_except_body(self):
        ns = await self.load()
        boom = "ValueError('boom')"
        self.assertEqual(
            await ns['apply-once'](ns['exc-dyn-wind']),
            [["in", boom], ["body", boom, 0], ["out", boom],
             ["handler", boom], ["after", "None"], ["back", "None"],
             ["in", boom], ["body", boom, 5], ["out", boom],
             ["handler", boom], ["after", "None"], ["back", "None"]])


    async def test_capture_in_an_after_thunk_is_refused(self):
        ns = await self.load()
        self.assertEqual(
            await ns['refused-capture'](ns['exc-in-after']),
            [["in",
              ["KoskariPromptUnreachable",
               "cannot capture a continuation from inside a dyn-wind"
               " whose after segment is in flight"]],
             0])


    async def test_capture_in_an_exit_is_refused(self):
        ns = await self.load()
        self.assertEqual(
            await ns['refused-capture'](ns['exc-in-exit']),
            [[["KoskariPromptUnreachable",
               "cannot capture a continuation from inside a with whose"
               " exit is in flight"]],
             0])


# The end.
