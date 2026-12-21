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

A continuation captured inside a generator, a yield-from delegate, the
function or a source of a transform, the __iter__ a transform's first
request of a source runs, or a defer awaited from Koskari holds the
step it was captured in. Applied in that step, in a later one, from the
consumer or from another context, it puts the generator's span and
every frame that has run since back at the capture point. The iterators
themselves are not put back: a source goes on from where it is. A
provider busy elsewhere or whose sources have changed refuses the
application, among dyn-winds as anywhere. A capture in a region
handling an exception copies the exception with it; one in a dyn-wind's
segment or a with's enter or exit finishes that call where it is
applied, unless a transfer made the call. A shift in a generator whose
reset is outside it holds the same when a Koskari frame steps the
generator.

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


    async def test_a_later_step_leaves_and_enters_its_dyn_wind(self):
        # each yield leaves the dyn-wind and each step enters it; the
        # application in the second step leaves it and enters the copy
        ns = await self.load()
        self.assertEqual(
            await ns['wound-later-step'](),
            [["a", 1], ["b", 1],
             ["in", ["first", 0], "out",
              "in", "applying", "out", "in", ["first", 1], "out",
              "in", "out",
              "in", "out"],
             []])


    async def test_a_later_step_from_another_frame_does_the_same(self):
        ns = await self.load()
        self.assertEqual(
            await ns['wound-later-step-other-frame'](),
            await ns['wound-later-step']())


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


class TestPythonSteppedTransform(CaptureAcrossSteps):
    """
    A continuation captured in a step of a transform that Python made
    """

    async def test_dead_in_a_later_step(self):
        ns = await self.load()
        self.assertEqual(
            await ns['python-stepped-map'](),
            [[1, 2, 3], [_DEAD], _DEAD])


class TestAwaitedCapture(CaptureAcrossSteps):
    """
    A continuation captured inside a defer awaited from Koskari
    """

    async def test_a_capture_inside_an_awaited_defer(self):
        ns = await self.load()
        self.assertEqual(
            await ns['defer-awaited'](),
            [0, 1])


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


    async def test_captured_while_the_delegate_closes(self):
        ns = await self.load()
        self.assertEqual(
            await ns['yield-from-close-in-flight'](),
            ["i1", ["inner finally", 0], "closed",
             ["inner finally", 7], "closed"])


    async def test_a_throw_into_a_copy_reaches_its_delegate(self):
        ns = await self.load()
        self.assertEqual(
            await ns['yield-from-throw-into-a-copy'](),
            ["i1", ["caught", 0, "t"], ["caught", 7, "t"],
             ["again", 7, "u"], "i2"])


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


    async def test_zip_longest_refused_once_it_retired_the_source(self):
        ns = await self.load()
        self.assertEqual(
            await ns['zip-longest-retired'](),
            [[["a", 0], "p"], [["b", 0], "q"], [None, "r"],
             "cannot resume a zip-longest step: its sources have changed"])


    async def test_refused_once_the_transform_is_closed(self):
        ns = await self.load()
        self.assertEqual(
            await ns['closed-filter'](),
            [["a", 0],
             "cannot resume a filter step: its sources have changed"])


    async def test_refused_while_the_transform_steps_elsewhere(self):
        # the holder coroutine stepped the filter on its own chain and
        # holds the continuation; Python then steps the filter, and that
        # step resumes the holder, which applies it
        ns = await self.load()
        box = []
        log = []
        fut = asyncio.get_running_loop().create_future()
        fl = await ns['filter-busy'](box, log)
        coro = ns['holder'](fl, box, fut)
        waiting = coro.send(None)

        def resume_holder():
            fut.set_result(None)
            coro.send(None)

        ns['resume_holder'] = resume_holder
        self.assertIs(waiting, fut)
        self.assertEqual(next(iter(fl)), 2)
        self.assertEqual(
            log,
            [["ValueError", "filter is already being iterated"]])


    async def test_filter_step_restored_beneath_the_generator(self):
        ns = await self.load()
        self.assertEqual(
            await ns['filter-step-restored-beneath'](),
            [[["first", 0], ["first", 1]], [["b", 1]]])


    async def test_zip_row_restored_beneath_the_generator(self):
        ns = await self.load()
        self.assertEqual(
            await ns['zip-row-restored-beneath'](),
            [[0, 1], [["x", ["y", 1], "z"]]])


class TestTransformStepCapture(CaptureAcrossSteps):
    """
    A continuation captured in a source of each provider, applied from
    the consumer: the step goes on from what the capture held, and from
    where the provider's running fields and the sources are
    """

    async def take_applied(self, maker):
        """
        The script's take-applied over what the named maker builds
        """

        ns = await self.load()
        return await ns['take-applied'](ns[maker])


    async def test_accumulate_goes_on_from_its_total(self):
        self.assertEqual(
            await self.take_applied('over-accumulate'),
            [1, 3, 14, 26, 39, 53])


    async def test_compress_keeps_the_data_element_it_held(self):
        self.assertEqual(
            await self.take_applied('over-compress'),
            ["p", "q", "p", "r", "s", "t"])


    async def test_cycle_goes_on_from_its_buffer(self):
        self.assertEqual(
            await self.take_applied('over-cycle'),
            [1, 2, 11, 12, 13, 14, 1, 2, "enough"])


    async def test_dropwhile_stays_passed(self):
        self.assertEqual(
            await self.take_applied('over-dropwhile'),
            [2, 3, 11, 12, 13, 14])


    async def test_islice_goes_on_from_its_counters(self):
        self.assertEqual(
            await self.take_applied('over-islice'),
            [1, 3, 11, 14])


    async def test_pairwise_goes_on_from_its_held_element(self):
        self.assertEqual(
            await self.take_applied('over-pairwise'),
            [(1, 2), (2, 3), (3, 11), (11, 12), (12, 13), (13, 14)])


    async def test_starmap_over_a_zip(self):
        self.assertEqual(
            await self.take_applied('over-starmap'),
            [2, 4, 22, 24, 26, 28])


    async def test_takewhile_goes_on(self):
        self.assertEqual(
            await self.take_applied('over-takewhile'),
            [1, 2, 11, 12, 13, 14])


    async def test_zip_longest_keeps_the_row_it_was_filling(self):
        self.assertEqual(
            await self.take_applied('over-zip-longest'),
            [("p", 1), ("q", 2), ("p", 11),
             (None, 12), (None, 13), (None, 14)])


    async def test_demand_iter_goes_on(self):
        self.assertEqual(
            await self.take_applied('over-demand-iter'),
            [1, 2, 11, 12, 13, 14])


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


    async def test_refused_once_the_filter_let_go_of_the_iterator(self):
        ns = await self.load()
        self.assertEqual(
            await ns['iter-method-after-a-close'](),
            [[1, "cannot resume a filter step: its sources have changed"],
             ["iter"]])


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


    async def test_a_refusal_in_the_restore_of_the_seam(self):
        # the chain's step frame is the seam; the apply of its capture
        # refuses before any piece is linked
        ns = await self.load()
        self.assertEqual(
            await ns['chain-moved-on-in-its-step'](),
            ["cannot resume a chain step: its sources have changed"])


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


    async def test_capture_in_an_after_thunk_is_taken(self):
        ns = await self.load()
        self.assertEqual(
            await ns['capture-under-raise'](ns['exc-in-after']),
            [["in", 0, ["ValueError", "boom"]], 1])


    async def test_capture_in_an_exit_is_taken(self):
        ns = await self.load()
        self.assertEqual(
            await ns['capture-under-raise'](ns['exc-in-exit']),
            [[0, ["ValueError", "boom"]], 1])


class TestCaptureInACallInFlight(CaptureAcrossSteps):
    """
    A continuation captured inside a dyn-wind's segment or a with's
    __enter__ or __exit__ is applied inside that call as any other is,
    the call entered once. Applied once the call is over, it finishes
    the call again and the dyn-wind or with completes with what it
    held. One captured inside a call a transfer made is refused there
    """

    after_refusal = [
        "KoskariPromptUnreachable",
        "cannot apply a continuation captured inside a dyn-wind whose"
        " after segment was in flight"]


    async def test_loop_inside_one_after_segment(self):
        ns = await self.load()
        self.assertEqual(
            await ns['loop-in-after'](),
            ["in", "body", "out", 0, 1, 2])


    async def test_loop_inside_one_exit(self):
        ns = await self.load()
        self.assertEqual(
            await ns['loop-in-exit'](),
            ["enter", "body", "exit", 0, 1, 2])


    async def test_loop_inside_an_after_segment_an_application_runs(self):
        ns = await self.load()
        outs = [["out", 0], ["out", 1], ["out", 2]]
        self.assertEqual(
            await ns['loop-in-applied-after'](),
            [["top", 0], "in", *outs, ["top", 7], "in", *outs])


    async def test_loop_inside_an_after_segment_a_yield_runs(self):
        ns = await self.load()
        outs = [["out", 0], ["out", 1], ["out", 2]]
        self.assertEqual(
            await ns['loop-in-yield-after'](),
            [[1, 2], ["in", *outs, "in", *outs, "past"]])


    async def test_loop_inside_an_after_segment_a_root_yield_runs(self):
        ns = await self.load()
        outs = [["out", 0], ["out", 1], ["out", 2]]
        self.assertEqual(
            await ns['loop-in-yield-after-by-list'](),
            [[1, 2], ["in", *outs, "in", *outs, "past"]])


    async def test_applied_after_the_after_segment_returned(self):
        ns = await self.load()
        past = ["past", "value"]
        self.assertEqual(
            await ns['applied-after-the-segment-returned'](1),
            ["in", "body", ["out", 0], past, ["out", 1], past, "end"])


    async def test_applied_twice_after_the_after_segment_returned(self):
        ns = await self.load()
        past = ["past", "value"]
        self.assertEqual(
            await ns['applied-after-the-segment-returned'](2),
            ["in", "body", ["out", 0], past, ["out", 1], past,
             ["out", 2], past, "end"])


    async def test_applied_after_the_before_segment_returned(self):
        ns = await self.load()
        self.assertEqual(
            await ns['applied-after-the-before-segment-returned'](),
            [["in", 0], "body", "out", ["in", 5], "body", "out", "end"])


    async def test_applied_after_the_exit_returned(self):
        ns = await self.load()
        self.assertEqual(
            await ns['applied-after-the-exit-returned'](),
            ["body", ["exit", 0], "past", ["exit", 5], "past", "end"])


    async def test_applied_after_the_exit_of_a_raise_returned(self):
        ns = await self.load()
        boom = "ValueError('boom')"
        past = ["past", ["ValueError", "boom"], "None"]
        self.assertEqual(
            await ns['applied-after-the-exit-of-a-raise-returned'](),
            [["exit", 0, boom], past, ["exit", 5, boom], past])


    async def test_shift_in_the_exit_of_a_raise(self):
        ns = await self.load()
        boom = "ValueError('boom')"
        raised = ["ValueError", "boom"]
        self.assertEqual(
            await ns['shift-in-the-exit-of-a-raise'](),
            [["shifted", "None"], ["exit", 9, boom], raised,
             ["exit", 10, boom], raised])


    async def test_applied_in_a_later_run_of_the_after_segment(self):
        ns = await self.load()
        self.assertEqual(
            await ns['applied-in-a-later-run-of-the-segment'](),
            ["in", ["out", 0], "in", ["out", 0], ["out", 9], "end"])


    async def test_applied_after_a_segment_an_application_ran(self):
        ns = await self.load()
        self.assertEqual(
            await ns['applied-after-a-segment-an-application-ran'](),
            [["top", 0], "in", ["out", 0], ["top", 7], "in", ["out", 0],
             self.after_refusal])


class TestShiftAcrossAGenerator(CaptureAcrossSteps):
    """
    A shift in a generator whose reset is outside it. Across a step a
    Koskari frame makes, the continuation holds the generator's body
    and the frames stepping it, and the generator is finished until
    the continuation is applied. Across a step Python makes, the shift
    is refused.
    """

    first = [["first", 1], ["second", 1]]
    second = [["first", 2], ["second", 2]]


    async def test_applied_once(self):
        ns = await self.load()
        self.assertEqual(
            await ns['shift-across-a-stepped-generator'](),
            [["gen in", "shifted", ["gen got", 1], "gen out", "end"],
             self.first])


    async def test_applied_twice(self):
        ns = await self.load()
        self.assertEqual(
            await ns['shift-across-a-stepped-generator-twice'](),
            [["gen in", ["gen got", 1], "gen out", "end",
              ["gen got", 2], "gen out", "end"],
             self.first + self.second])


    async def test_the_generator_is_finished_until_applied(self):
        ns = await self.load()
        self.assertEqual(
            await ns['generator-finished-by-a-shift'](),
            ["finished", ["first", 1], ["second", 1], "finished"])


    async def test_refused_across_a_step_python_makes(self):
        ns = await self.load()
        self.assertEqual(
            await ns['shift-across-a-python-stepped-generator'](),
            ["KoskariPromptUnreachable",
             "cannot abort across a generator boundary"])


# The end.
