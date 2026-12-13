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
tests.reproducers.test_iter_verbs

Full-stack reproducer: iter-next, iter-send, iter-throw and iter-close
step a Koskari generator, a transform, and Python's sync and async
iterators alike, on the caller's evaluator.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""


import asyncio
import os
import unittest

import pytest

import koskari.builtins
from koskari.cli.host import run_file_async
from koskari.lib import KoskariSyncViolation, demand_call
from koskari.module import new_module
from tests import SlowAIter


pytestmark = pytest.mark.phase_reproducers

_SCRIPT = os.path.join(
    os.path.dirname(__file__), 'scripts', 'iter_verbs.ki')


def py_echo():
    got = yield 0
    while True:
        got = yield got


def py_returner():
    yield 1
    return 9


def raiser_at_once():
    raise ValueError("from the generator")
    yield


def py_catcher():
    try:
        yield 1
    except ValueError:
        yield "caught"


def py_cleanup(log):
    try:
        yield 1
    finally:
        log.append("cleaned")


async def py_aecho():
    got = yield 0
    while True:
        await asyncio.sleep(0)
        got = yield got


async def py_acatcher():
    try:
        yield 1
    except ValueError:
        await asyncio.sleep(0)
        yield "caught"


async def py_acleanup(log):
    try:
        yield 1
    finally:
        await asyncio.sleep(0)
        log.append("cleaned")


class Counter:
    """
    An async iterator with __anext__ alone
    """

    def __init__(self):
        self.n = 0


    def __aiter__(self):
        return self


    async def __anext__(self):
        await asyncio.sleep(0)
        self.n += 1
        return self.n


class Ending:
    """
    An async iterator of one element whose __anext__ never suspends
    """

    def __init__(self):
        self.done = False


    def __aiter__(self):
        return self


    async def __anext__(self):
        if self.done:
            raise StopAsyncIteration
        self.done = True
        return 1


class Verbs:
    """
    A sync iterator with its own throw and close
    """

    def __init__(self, log):
        self.log = log


    def __iter__(self):
        return self


    def __next__(self):
        return 1


    def throw(self, exc):
        return "class"


    def close(self):
        self.log.append("class")


class Sender:
    """
    A sync iterator with its own send
    """

    def __iter__(self):
        return self


    def __next__(self):
        return 1


    def send(self, value):
        return value


class Ender:
    """
    A sync iterator whose end carries a value
    """

    def __iter__(self):
        return self


    def __next__(self):
        raise StopIteration(9)


class BothEnder(Ender):
    """
    An iterator of both protocols whose sync end carries a value
    """

    def __aiter__(self):
        return self


    async def __anext__(self):
        raise StopAsyncIteration


class TestIterVerbs(unittest.IsolatedAsyncioTestCase):
    """
    The iteration verbs over each kind of iterator
    """

    async def load(self):
        mod = new_module('tests.reproducers.iter_verbs')
        await run_file_async(mod, _SCRIPT)
        return vars(mod)


    # === a Koskari generator ===


    async def test_generator_send(self):
        ns = await self.load()
        self.assertEqual(
            await ns['step-all'](ns['echo'](), [5, 6]), [0, 5, 6])


    async def test_generator_send_suspends_an_async_caller(self):
        ns = await self.load()
        self.assertEqual(
            await ns['step-all'](ns['sleepy'](), [7]), [0, 7])


    async def test_generator_send_refuses_suspension_under_demand(self):
        ns = await self.load()
        with self.assertRaises(KoskariSyncViolation):
            demand_call(ns['step-all'], ns['sleepy'](), [7])


    async def test_generator_send_carries_the_return_value(self):
        ns = await self.load()
        it = ns['returner']()
        self.assertEqual(await ns['next-or'](it, None), 1)
        self.assertEqual(await ns['send-to-end'](it, None), ["stop", 9])


    async def test_generator_next_default(self):
        ns = await self.load()
        it = ns['returner']()
        self.assertEqual(await ns['next-or'](it, "done"), 1)
        self.assertEqual(await ns['next-or'](it, "done"), "done")


    async def test_next_is_iter_next(self):
        ns = await self.load()
        it = ns['echo']()
        self.assertEqual(await ns['old-next'](it), 0)


    async def test_generator_throw(self):
        ns = await self.load()
        it = ns['catcher']()
        self.assertEqual(await ns['next-or'](it, None), 1)
        self.assertEqual(
            await ns['throw-one'](it, ValueError("boom")), "caught")


    async def test_generator_throw_takes_a_class(self):
        ns = await self.load()
        it = ns['catcher']()
        self.assertEqual(await ns['next-or'](it, None), 1)
        self.assertEqual(await ns['throw-one'](it, ValueError), "caught")


    async def test_generator_throw_when_finished(self):
        ns = await self.load()
        it = ns['returner']()
        self.assertEqual(await ns['next-or'](it, None), 1)
        self.assertEqual(await ns['next-or'](it, "done"), "done")
        with self.assertRaises(ValueError):
            await ns['throw-one'](it, ValueError("late"))


    async def test_generator_throw_before_the_first_step(self):
        ns = await self.load()
        self.assertEqual(await ns['throw-unstarted'](), ["early", "closed"])


    async def test_generator_close(self):
        ns = await self.load()
        self.assertEqual(await ns['close-cleanup'](),
                         ["cleaned", None, None])


    async def test_generator_close_before_the_first_step(self):
        ns = await self.load()
        self.assertEqual(await ns['close-unstarted'](), [None, "closed"])


    async def test_generator_close_refuses_a_yield(self):
        ns = await self.load()
        it = ns['stubborn']()
        self.assertEqual(await ns['next-or'](it, None), 1)
        with self.assertRaisesRegex(RuntimeError, "ignored GeneratorExit"):
            await ns['close-one'](it)


    # === a transform ===


    async def test_transform_next_suspends(self):
        ns = await self.load()
        self.assertEqual(
            await ns['next-twice'](await ns['mapped']([1, 2])), [2, 4])


    async def test_transform_close(self):
        ns = await self.load()
        it = await ns['mapped']([1, 2])
        self.assertEqual(await ns['next-or'](it, None), 2)
        self.assertIsNone(await ns['close-one'](it))
        self.assertEqual(await ns['next-or'](it, "ended"), "ended")


    async def test_transform_send_none_is_a_next(self):
        ns = await self.load()
        firsts = [2, 1, (1, 3)]
        for it, first in zip(await ns['transforms'](), firsts):
            with self.subTest(kind=type(it).__name__):
                self.assertEqual(await ns['send-one'](it, None), first)


    async def test_transform_refuses_a_sent_value(self):
        ns = await self.load()
        firsts = [2, 1, (1, 3)]
        for it, first in zip(await ns['transforms'](), firsts):
            with self.subTest(kind=type(it).__name__):
                with self.assertRaises(TypeError):
                    await ns['send-one'](it, 5)
                self.assertEqual(await ns['next-or'](it, "ended"), first)


    async def test_transform_throw_raises_and_stays_open(self):
        ns = await self.load()
        seconds = [4, 2, (2, 4)]
        for it, second in zip(await ns['transforms'](), seconds):
            with self.subTest(kind=type(it).__name__):
                await ns['next-or'](it, None)
                with self.assertRaisesRegex(ValueError, "thrown"):
                    await ns['throw-one'](it, ValueError("thrown"))
                self.assertEqual(await ns['next-or'](it, "ended"), second)


    async def test_transform_throw_of_generator_exit_closes(self):
        ns = await self.load()
        for it in await ns['transforms']():
            with self.subTest(kind=type(it).__name__):
                await ns['next-or'](it, None)
                with self.assertRaises(GeneratorExit):
                    await ns['throw-one'](it, GeneratorExit())
                self.assertEqual(await ns['next-or'](it, "ended"), "ended")


    async def test_transform_aclose_returns_none(self):
        ns = await self.load()
        for it in await ns['transforms']():
            with self.subTest(kind=type(it).__name__):
                self.assertIsNone(await ns['aclose-of'](it))
                self.assertIsNone(await ns['aclose-of'](it))
                self.assertEqual(await ns['next-or'](it, "ended"), "ended")


    async def test_started_transform_aclose_returns_none(self):
        ns = await self.load()
        for it in await ns['transforms']():
            with self.subTest(kind=type(it).__name__):
                await ns['next-or'](it, None)
                self.assertIsNone(await ns['aclose-of'](it))
                self.assertEqual(await ns['next-or'](it, "ended"), "ended")


    async def test_transform_aclose_from_python(self):
        ns = await self.load()
        for it in await ns['transforms']():
            with self.subTest(kind=type(it).__name__):
                self.assertIsNone(await it.aclose())


    # === a Python sync iterator ===


    async def test_python_generator_send(self):
        ns = await self.load()
        self.assertEqual(await ns['step-all'](py_echo(), [5, 6]), [0, 5, 6])


    async def test_python_generator_send_carries_the_return_value(self):
        ns = await self.load()
        it = py_returner()
        self.assertEqual(await ns['next-or'](it, None), 1)
        self.assertEqual(await ns['send-to-end'](it, 3), ["stop", 9])


    async def test_python_generator_send_of_none_carries_the_return_value(
            self):
        ns = await self.load()
        # the site first steps an iterator through its send method
        self.assertEqual(await ns['send-to-end'](Sender(), 3), None)
        for name in ('send-to-end', 'value-send-to-end'):
            with self.subTest(name=name):
                it = py_returner()
                self.assertEqual(await ns['next-or'](it, None), 1)
                self.assertEqual(await ns[name](it, None), ["stop", 9])


    async def test_python_generator_next_carries_the_return_value(self):
        ns = await self.load()
        for name in ('next-to-end', 'value-next-to-end'):
            with self.subTest(name=name):
                it = py_returner()
                self.assertEqual(await ns['next-or'](it, None), 1)
                self.assertEqual(await ns[name](it), ["stop", 9])


    async def test_python_class_next_carries_the_end_value(self):
        ns = await self.load()
        for name in ('next-to-end', 'value-next-to-end'):
            with self.subTest(name=name):
                # twice, so the site's remembered method ends one too
                self.assertEqual(await ns[name](Ender()), ["stop", 9])
                self.assertEqual(await ns[name](Ender()), ["stop", 9])


    async def test_next_site_over_static_and_class_iterators(self):
        # one site meets a built-in iterator, a class's, another
        # built-in type's and the first again
        ns = await self.load()
        for name in ('old-next', 'next-twice'):
            with self.subTest(name=name):
                step = ns[name]
                want = 0 if name == 'old-next' else [0, 1]
                ranged = iter(range(5))
                self.assertEqual(await step(ranged), want)
                self.assertEqual(await step(iter(range(5))), want)
                self.assertIsNotNone(await step(Counter()))
                self.assertEqual(await step(iter([0, 1, 2])), want)
                self.assertEqual(await step(iter(range(5))), want)
                self.assertEqual(await step(iter((0, 1))), want)


    async def test_next_site_default_over_static_iterators(self):
        ns = await self.load()
        step = ns['next-or']
        it = iter(range(2))
        self.assertEqual(await step(it, "end"), 0)
        self.assertEqual(await step(it, "end"), 1)
        self.assertEqual(await step(it, "end"), "end")
        self.assertEqual(await step(it, "end"), "end")
        self.assertEqual(await step(iter([7]), "end"), 7)


    async def test_next_site_ends_and_fails_as_the_iterator_does(self):
        def raiser():
            yield 1
            raise ValueError("from the generator")

        ns = await self.load()
        for name in ('next-to-end', 'value-next-to-end'):
            with self.subTest(name=name):
                step = ns[name]
                # the site settles on the generator's type first
                it = py_returner()
                self.assertIsNone(await step(it))
                self.assertEqual(await step(it), ["stop", 9])
                self.assertEqual(await step(iter(())), ["stop", None])
                it = raiser()
                self.assertIsNone(await step(it))
                with self.assertRaisesRegex(ValueError, "from the generator"):
                    await step(it)
                with self.assertRaisesRegex(ValueError, "from the generator"):
                    await ns['next-or'](raiser_at_once(), "end")


    async def test_sync_step_under_demand_carries_the_end_value(self):
        ns = await self.load()
        for name in ('next-to-end', 'value-next-to-end'):
            with self.subTest(name=name):
                self.assertEqual(
                    demand_call(ns[name], BothEnder()), ["stop", 9])


    async def test_python_iterator_send_of_none_is_a_next(self):
        ns = await self.load()
        self.assertEqual(await ns['send-one'](iter([4, 5]), None), 4)


    async def test_python_iterator_without_send(self):
        ns = await self.load()
        with self.assertRaisesRegex(TypeError, "takes no sent value"):
            await ns['send-one'](iter([4, 5]), 1)


    async def test_send_refusal_does_not_name_a_form(self):
        ns = await self.load()
        for form in ('send-one', 'delegated-send'):
            with self.subTest(form=form):
                with self.assertRaises(TypeError) as caught:
                    await ns[form](iter([4, 5]), 1)
                self.assertEqual(
                    str(caught.exception),
                    'a "list_iterator" iterator takes no sent value')


    async def test_python_generator_throw(self):
        ns = await self.load()
        it = py_catcher()
        self.assertEqual(await ns['next-or'](it, None), 1)
        self.assertEqual(
            await ns['throw-one'](it, ValueError("boom")), "caught")


    async def test_python_iterator_without_throw(self):
        ns = await self.load()
        with self.assertRaisesRegex(ValueError, "boom"):
            await ns['throw-one'](iter([4, 5]), ValueError("boom"))


    async def test_python_generator_close(self):
        ns = await self.load()
        log = []
        it = py_cleanup(log)
        self.assertEqual(await ns['next-or'](it, None), 1)
        self.assertIsNone(await ns['close-one'](it))
        self.assertEqual(log, ["cleaned"])


    async def test_python_iterator_without_close(self):
        ns = await self.load()
        self.assertIsNone(await ns['close-one'](iter([4, 5])))


    # === a Python async iterator ===


    async def test_python_async_generator_send(self):
        ns = await self.load()
        self.assertEqual(
            await ns['step-all'](py_aecho(), [5, 6]), [0, 5, 6])


    async def test_python_async_iterator_send_of_none_is_a_next(self):
        ns = await self.load()
        self.assertEqual(await ns['send-one'](Counter(), None), 1)


    async def test_python_async_iterator_without_asend(self):
        ns = await self.load()
        with self.assertRaisesRegex(TypeError, "takes no sent value"):
            await ns['send-one'](Counter(), 1)


    async def test_python_async_generator_throw(self):
        ns = await self.load()
        it = py_acatcher()
        self.assertEqual(await ns['next-or'](it, None), 1)
        self.assertEqual(
            await ns['throw-one'](it, ValueError("boom")), "caught")


    async def test_python_async_iterator_without_athrow(self):
        ns = await self.load()
        with self.assertRaisesRegex(ValueError, "boom"):
            await ns['throw-one'](Counter(), ValueError("boom"))


    async def test_python_async_generator_close(self):
        ns = await self.load()
        log = []
        it = py_acleanup(log)
        self.assertEqual(await ns['next-or'](it, None), 1)
        self.assertIsNone(await ns['close-one'](it))
        self.assertEqual(log, ["cleaned"])


    async def test_python_async_iterator_without_aclose(self):
        ns = await self.load()
        self.assertIsNone(await ns['close-one'](Counter()))


    async def test_python_async_iterator_next_default(self):
        ns = await self.load()
        for form in ('next-or', 'apply-next-or'):
            for make in (Ending, lambda: SlowAIter([1])):
                with self.subTest(form=form, make=make):
                    it = make()
                    self.assertEqual(await ns[form](it, "end"), 1)
                    self.assertEqual(await ns[form](it, "end"), "end")


    # === one site, several iterators ===


    async def primed(self, ns, *its):
        for it in its:
            await ns['next-or'](it, None)
        return list(its)


    async def test_send_site_over_mixed_iterators(self):
        ns = await self.load()
        its = await self.primed(
            ns, py_echo(), py_echo(), ns['echo'](), py_echo(),
            py_aecho(), ns['echo'](), py_echo())
        self.assertEqual(await ns['send-each'](its, 5), [5] * 7)


    async def test_send_site_ends_a_python_generator(self):
        ns = await self.load()
        its = await self.primed(ns, py_echo(), py_returner())
        self.assertEqual(await ns['send-each-to-end'](its, 5),
                         [5, ("stop", 9)])


    async def test_send_site_first_met_by_a_koskari_generator(self):
        ns = await self.load()
        its = await self.primed(
            ns, ns['echo'](), ns['echo'](), py_echo(), ns['sleepy'](),
            py_aecho(), ns['echo'](), py_echo(), ns['echo']())
        self.assertEqual(await ns['send-each'](its, 5), [5] * 8)


    async def test_send_site_ends_a_koskari_generator(self):
        ns = await self.load()
        its = await self.primed(
            ns, ns['echo'](), ns['returner'](), ns['echo'](),
            py_returner())
        self.assertEqual(await ns['send-each-to-end'](its, 5),
                         [5, ("stop", 9), 5, ("stop", 9)])


    async def test_throw_site_over_mixed_iterators(self):
        ns = await self.load()
        its = await self.primed(
            ns, py_catcher(), py_catcher(), ns['catcher'](),
            py_catcher(), py_acatcher(), py_catcher())
        self.assertEqual(
            await ns['throw-each'](its, ValueError("boom")),
            ["caught"] * 6)


    async def test_throw_site_ends_a_python_generator(self):
        ns = await self.load()
        its = await self.primed(ns, py_catcher(), py_returner())
        with self.assertRaises(ValueError):
            await ns['throw-each'](its, ValueError("boom"))


    async def test_close_site_over_mixed_iterators(self):
        ns = await self.load()
        log = []
        its = await self.primed(
            ns, py_cleanup(log), py_cleanup(log), ns['cleanup'](log),
            py_cleanup(log), py_acleanup(log), py_cleanup(log))
        its.append(iter([1]))
        self.assertEqual(await ns['close-each'](its), [None] * 7)
        self.assertEqual(log, ["cleaned"] * 6)


    async def test_throw_site_honours_an_instance_throw(self):
        ns = await self.load()
        log = []
        shadowed = Verbs(log)
        shadowed.throw = lambda exc: "instance"
        self.assertEqual(
            await ns['throw-each']([Verbs(log), shadowed], ValueError("boom")),
            ["class", "instance"])


    async def test_close_site_honours_an_instance_close(self):
        ns = await self.load()
        log = []
        shadowed = Verbs(log)
        shadowed.close = lambda: log.append("instance")
        self.assertEqual(
            await ns['close-each']([Verbs(log), shadowed]), [None, None])
        self.assertEqual(log, ["class", "instance"])


    # === the verbs as values ===


    async def test_verbs_as_values(self):
        ns = await self.load()
        self.assertEqual(await ns['as-values'](), [0, 4, None, "closed"])


    async def test_next_mapped_over_generators(self):
        ns = await self.load()
        its = [ns['sleepy'](), ns['echo']()]
        self.assertEqual(await ns['map-next'](its), [0, 0])


    async def test_not_an_iterator(self):
        ns = await self.load()
        with self.assertRaises(TypeError):
            await ns['send-one'](3, 1)
        with self.assertRaises(TypeError):
            await ns['close-one'](3)


    # === called from Python ===


    async def test_verbs_from_python(self):
        ns = await self.load()
        bltns = vars(koskari.builtins)

        it = ns['echo']()
        self.assertEqual(bltns['iter-next'](it), 0)
        self.assertEqual(bltns['iter-send'](it, 3), 3)
        self.assertIsNone(bltns['iter-close'](it))
        self.assertEqual(bltns['iter-next'](it, "closed"), "closed")


    # === arguments spread from a list ===


    async def test_verbs_take_spread_arguments(self):
        ns = await self.load()

        self.assertEqual(
            list(await ns['spread-iter']([[1, 2]])), [1, 2])

        it = ns['echo']()
        self.assertEqual(await ns['spread-next']([it]), 0)
        self.assertEqual(await ns['spread-send']([it, 4]), 4)
        with self.assertRaises(KeyError):
            await ns['spread-throw']([it, KeyError("thrown")])
        self.assertIsNone(await ns['spread-close']([it]))

        self.assertEqual(await ns['spread-next']([iter([]), "empty"]), "empty")
        self.assertEqual(
            await ns['spread-next-after'](iter([]), ["empty"]), "empty")


    async def test_spread_verb_arity_is_the_function_s(self):
        ns = await self.load()
        with self.assertRaises(TypeError):
            await ns['spread-iter']([[1], [2]])
        with self.assertRaises(TypeError):
            await ns['spread-send']([iter([])])


# The end.
