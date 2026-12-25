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
tests.reproducers.test_iter_electors

Full-stack reproducer: an iteration instruction that has settled on a
way to step its receiver answers as the unsettled instruction, the
verb called as a value, and Python's own next do. Each kind of
receiver is stepped through each, and a site is shown receivers that
disagree with what it settled on.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""


import os
import unittest
import weakref

import pytest

from koskari.cli.host import run_file_async
from koskari.lib import KoskariSyncViolation, demand_call, map as kmap
from koskari.module import new_module


pytestmark = pytest.mark.phase_reproducers

_SCRIPT = os.path.join(
    os.path.dirname(__file__), 'scripts', 'iter_electors.ki')

# steps per run: past the point where a site settles
_RUN = 24


class Declared:
    """
    An iterator written in Python
    """

    def __init__(self):
        self.n = 0


    def __iter__(self):
        return self


    def __next__(self):
        self.n += 1
        return -self.n


    def send(self, value):
        return ("py-sent", value)


class Unversioned(type):
    """
    A metaclass with its own mro. CPython gives its classes no type
    version tag on 3.9 and from 3.13
    """

    def mro(cls):
        return super().mro()


def python_generator():
    """
    A Python generator that answers a send with what was sent
    """

    got = None
    n = 0
    while True:
        n += 1
        got = yield (n if got is None else ("echo", got))


class TestIterElectors(unittest.IsolatedAsyncioTestCase):
    """
    One site, many receivers
    """

    async def load(self):
        mod = self.mod = new_module('tests.reproducers.iter_electors')
        await run_file_async(mod, _SCRIPT)
        return vars(mod)


    def receivers(self, ns):
        """
        Each kind of receiver: a name, a maker, and its first _RUN
        elements
        """

        return [
            ("generator", lambda: ns['count-to'](1000),
             list(range(1, _RUN + 1))),
            ("list iterator", lambda: iter(list(range(100))),
             list(range(_RUN))),
            ("python generator", python_generator,
             list(range(1, _RUN + 1))),
            ("koskari class", ns['Sync'],
             [10 * i for i in range(1, _RUN + 1)]),
            ("python class", Declared,
             [-i for i in range(1, _RUN + 1)]),
            ("async koskari class", ns['Async'],
             [100 * i for i in range(1, _RUN + 1)]),
            ("class with both", ns['Both'],
             [["async", i] for i in range(1, _RUN + 1)]),
        ]

    async def take_var(self, ns, it, n):
        """
        n elements of it through the site that reads the module's held
        """

        self.mod.held = it
        try:
            return await ns['take-var'](n)
        finally:
            self.mod.held = None



    async def next_ways(self, ns, it, n):
        """
        n elements of it through each next site in turn
        """

        box = {"it": it}
        per = n // 4
        out = []
        out += await ns['take-fast'](it, per)
        out += await self.take_var(ns, it, per)
        out += await ns['take-object'](box, per)
        out += await ns['take-value'](it, n - 3 * per)
        return out


    # === every receiver through every next site ===


    async def test_each_receiver_alone(self):
        ns = await self.load()
        for name, make, want in self.receivers(ns):
            for site in ('take-fast', 'take-value'):
                with self.subTest(receiver=name, site=site):
                    self.assertEqual(await ns[site](make(), _RUN), want)
            with self.subTest(receiver=name, site='take-var'):
                self.assertEqual(
                    await self.take_var(ns, make(), _RUN), want)
            with self.subTest(receiver=name, site='take-object'):
                self.assertEqual(
                    await ns['take-object']({"it": make()}, _RUN), want)


    async def test_one_iterator_across_the_sites(self):
        ns = await self.load()
        for name, make, want in self.receivers(ns):
            with self.subTest(receiver=name):
                self.assertEqual(
                    await self.next_ways(ns, make(), _RUN), want)


    async def test_a_site_shown_every_receiver_in_turn(self):
        ns = await self.load()
        for _ in range(3):
            for name, make, want in self.receivers(ns):
                with self.subTest(receiver=name):
                    self.assertEqual(
                        await ns['take-fast'](make(), _RUN), want)


    async def test_a_site_shown_a_new_receiver_each_step(self):
        ns = await self.load()
        kinds = self.receivers(ns)
        for _ in range(_RUN):
            for name, make, want in kinds:
                with self.subTest(receiver=name):
                    self.assertEqual(
                        await ns['take-fast'](make(), 2), want[:2])


    async def test_python_next_agrees(self):
        ns = await self.load()
        for name, make, want in self.receivers(ns)[:5]:
            with self.subTest(receiver=name):
                it = iter(make())
                self.assertEqual([next(it) for _ in range(_RUN)], want)


    # === the end of the iteration ===


    async def test_the_end_raises_at_a_settled_site(self):
        ns = await self.load()
        for name, make in (
                ("generator", lambda: ns['count-to'](_RUN)),
                ("list iterator", lambda: iter(list(range(_RUN))))):
            with self.subTest(receiver=name):
                it = make()
                for _ in range(_RUN):
                    self.assertEqual(
                        (await ns['take-or-stop'](it))[0], "value")
                self.assertEqual(
                    await ns['take-or-stop'](it), ["stop", None])
                self.assertEqual(
                    await ns['take-or-stop'](it), ["stop", None])


    async def test_the_default_at_a_settled_site(self):
        ns = await self.load()
        for name, make, first in (
                ("generator", lambda: ns['count-to'](_RUN), 1),
                ("list iterator", lambda: iter(list(range(_RUN))), 0)):
            with self.subTest(receiver=name):
                it = make()
                got = await ns['take-fast-default'](it, _RUN + 3)
                self.assertEqual(
                    got, list(range(first, first + _RUN)) + ["end"] * 3)


    # === a method replaced under a settled site ===


    async def test_koskari_method_replaced_after_settling(self):
        ns = await self.load()
        cls = ns['Sync']
        it = cls()
        self.assertEqual(
            await ns['take-fast'](it, _RUN),
            [10 * i for i in range(1, _RUN + 1)])
        cls.__next__ = ns['late-next']
        self.assertEqual(
            await ns['take-fast'](it, 2),
            [1000 * (_RUN + 1), 1000 * (_RUN + 2)])
        cls.__next__ = lambda self: "python"
        self.assertEqual(await ns['take-fast'](it, 2), ["python"] * 2)


    async def test_python_method_replaced_after_settling(self):
        ns = await self.load()

        class Local(Declared):
            pass

        it = Local()
        self.assertEqual(
            await ns['take-fast'](it, _RUN),
            [-i for i in range(1, _RUN + 1)])
        Local.__next__ = ns['late-next']
        self.assertEqual(
            await ns['take-fast'](it, 1), [1000 * (_RUN + 1)])


    # === the demand path at a site settled off it ===


    async def test_demand_caller_at_a_site_settled_on_async(self):
        ns = await self.load()
        await ns['take-fast'](ns['Both'](), _RUN)
        self.assertEqual(
            demand_call(ns['take-fast'], ns['Both'](), 3), [10, 20, 30])
        with self.assertRaises(KoskariSyncViolation):
            demand_call(ns['take-fast'], ns['Async'](), 1)
        self.assertEqual(
            await ns['take-fast'](ns['Both'](), 2),
            [["async", 1], ["async", 2]])


    # === send ===


    async def test_send_each_receiver(self):
        ns = await self.load()
        values = list(range(1, _RUN + 1))
        cases = [
            ("koskari class", ns['Sync'],
             [["sent", v] for v in values]),
            ("python class", Declared,
             [("py-sent", v) for v in values]),
        ]
        for name, make, want in cases:
            for site in ('send-all', 'send-value'):
                with self.subTest(receiver=name, site=site):
                    self.assertEqual(await ns[site](make(), values), want)


    async def test_send_into_generators(self):
        ns = await self.load()
        values = list(range(1, _RUN + 1))
        for site in ('send-all', 'send-value'):
            with self.subTest(site=site):
                gen = python_generator()
                next(gen)
                self.assertEqual(
                    await ns[site](gen, values),
                    [("echo", v) for v in values])


    async def test_a_send_site_shown_every_receiver_in_turn(self):
        ns = await self.load()
        values = list(range(1, _RUN + 1))
        for _ in range(3):
            self.assertEqual(
                await ns['send-all'](ns['Sync'](), values),
                [["sent", v] for v in values])
            self.assertEqual(
                await ns['send-all'](Declared(), values),
                [("py-sent", v) for v in values])
            gen = python_generator()
            next(gen)
            self.assertEqual(
                await ns['send-all'](gen, values),
                [("echo", v) for v in values])


    async def test_a_send_site_settled_on_a_generator_shown_others(self):
        values = list(range(1, _RUN + 1))
        nones = [None] * _RUN

        def started(ns):
            gen = python_generator()
            next(gen)
            return gen

        cases = [
            ("python generator", started,
             [("echo", v) for v in values]),
            ("python class", lambda ns: Declared(),
             [("py-sent", v) for v in values]),
            ("koskari class", lambda ns: ns['Sync'](),
             [["sent", v] for v in values]),
        ]
        for name, make, want in cases:
            with self.subTest(receiver=name):
                ns = await self.load()
                for _ in range(3):
                    self.assertEqual(
                        await ns['send-all'](ns['count-to'](1000), nones),
                        values)
                    self.assertEqual(
                        await ns['send-all'](make(ns), values), want)


    async def test_a_send_site_shown_two_kinds_of_generator_in_turn(self):
        ns = await self.load()
        values = list(range(1, _RUN + 1))
        nones = [None] * _RUN
        for _ in range(12):
            self.assertEqual(
                await ns['send-all'](ns['count-to'](1000), nones), values)
            self.assertEqual(
                await ns['send-all'](kmap(abs, range(-_RUN, 0)), nones),
                values[::-1])


    async def test_send_of_none_is_a_next_at_a_settled_site(self):
        ns = await self.load()
        it = ns['Sync']()
        await ns['send-all'](it, list(range(1, _RUN + 1)))
        self.assertEqual(await ns['send-all'](it, [None, None]), [10, 20])


    async def test_send_method_replaced_after_settling(self):
        ns = await self.load()
        cls = ns['Sync']
        it = cls()
        await ns['send-all'](it, list(range(1, _RUN + 1)))
        cls.send = lambda self, value: ("replaced", value)
        self.assertEqual(
            await ns['send-all'](it, [7]), [("replaced", 7)])


    # === for-each ===


    async def test_for_each_each_receiver(self):
        ns = await self.load()
        for name, make, want in self.receivers(ns):
            with self.subTest(receiver=name):
                self.assertEqual(
                    await ns['collect-some'](make(), _RUN), want)


    async def test_a_for_each_site_shown_every_receiver_in_turn(self):
        ns = await self.load()
        for _ in range(3):
            for name, make, want in self.receivers(ns):
                with self.subTest(receiver=name):
                    self.assertEqual(
                        await ns['collect-some'](make(), _RUN), want)


    async def test_for_each_method_replaced_mid_loop_class(self):
        ns = await self.load()
        cls = ns['Sync']
        it = cls()
        self.assertEqual(
            await ns['collect-some'](it, _RUN),
            [10 * i for i in range(1, _RUN + 1)])
        cls.__next__ = ns['late-next']
        self.assertEqual(
            await ns['collect-some'](it, 2),
            [1000 * (_RUN + 1), 1000 * (_RUN + 2)])


    # === a method replaced on a class with no version tag ===


    def next_sites(self, ns):
        """
        Each next site and for-each: a name and a taker of n elements
        """

        return [
            ("take-fast", ns['take-fast']),
            ("take-var", lambda it, n: self.take_var(ns, it, n)),
            ("take-object",
             lambda it, n: ns['take-object']({"it": it}, n)),
            ("collect-some", ns['collect-some']),
        ]


    async def test_unversioned_koskari_method_replaced(self):
        ns = await self.load()
        for site, take in self.next_sites(ns):
            with self.subTest(site=site):
                cls = Unversioned('Local', (ns['Sync'],), {})
                it = cls()
                self.assertEqual(
                    await take(it, _RUN),
                    [10 * i for i in range(1, _RUN + 1)])
                cls.__next__ = ns['late-next']
                self.assertEqual(
                    await take(it, 2),
                    [1000 * (_RUN + 1), 1000 * (_RUN + 2)])
                cls.__next__ = lambda self: "python"
                self.assertEqual(await take(it, 2), ["python"] * 2)


    async def test_unversioned_python_method_replaced(self):
        ns = await self.load()
        for site, take in self.next_sites(ns):
            with self.subTest(site=site):
                cls = Unversioned('Local', (Declared,), {})
                it = cls()
                self.assertEqual(
                    await take(it, _RUN), [-i for i in range(1, _RUN + 1)])
                cls.__next__ = lambda self: "python"
                self.assertEqual(await take(it, 2), ["python"] * 2)
                cls.__next__ = ns['late-next']
                self.assertEqual(
                    await take(it, 2),
                    [1000 * (_RUN + 1), 1000 * (_RUN + 2)])


    async def test_unversioned_async_method_replaced(self):
        ns = await self.load()
        cls = Unversioned('Local', (ns['Async'],), {})
        it = cls()
        self.assertEqual(
            await ns['take-fast'](it, _RUN),
            [100 * i for i in range(1, _RUN + 1)])
        cls.__anext__ = ns['late-next']
        self.assertEqual(
            await ns['take-fast'](it, 2),
            [1000 * (_RUN + 1), 1000 * (_RUN + 2)])


    # === a site's old method dropped as it remembers another ===


    async def test_python_method_deleted_as_a_next_site_refills(self):
        ns = await self.load()
        dropped = []

        class Fresh:
            def __init__(self):
                self.n = 0

            def __iter__(self):
                return self

            def __next__(self):
                self.n += 1
                return 100 * self.n

        class Dropper:
            def __del__(self):
                del Fresh.__next__
                dropped.append(True)

        class Settled(Declared):
            pass

        def old_next(self, keep=Dropper()):
            self.n += 1
            return -self.n

        Settled.__next__ = old_next
        del old_next

        self.assertEqual(await ns['take-fast'](Settled(), 3), [-1, -2, -3])
        Settled.__next__ = lambda self: "new"
        self.assertEqual(dropped, [])

        # the site forgets the old method, whose death removes the
        # method of the iterator it is remembering in its place; the
        # step then finds no method
        with self.assertRaises(TypeError):
            await ns['take-fast'](Fresh(), 2)
        self.assertEqual(dropped, [True])


    async def test_koskari_method_deleted_as_a_for_each_site_refills(self):
        ns = await self.load()
        dropped = []

        class Fresh:
            def __init__(self):
                self.n = 0

            def __iter__(self):
                return self

        class Dropper:
            def __del__(self):
                del Fresh.__next__
                dropped.append(True)

        class Settled(Fresh):
            pass

        Fresh.__next__ = await ns['make-next'](100, None)
        Settled.__next__ = await ns['make-next'](1, Dropper())

        self.assertEqual(await ns['collect-some'](Settled(), 3), [1, 2, 3])
        Settled.__next__ = await ns['make-next'](2, None)
        self.assertEqual(dropped, [])

        # the step resolved the method before the site forgot the old
        # one, whose death removes it from the class: the step calls
        # what it resolved
        self.assertEqual(await ns['collect-some'](Fresh(), 1), [100])
        self.assertEqual(dropped, [True])


    async def test_python_method_dropped_during_its_own_call(self):
        ns = await self.load()
        armed = []

        class Other:
            def __iter__(self):
                return self

            def __next__(self):
                return 7

        class Settled:
            def __iter__(self):
                return self

        def old_next(self):
            if not armed:
                return "warm"
            Settled.__next__ = lambda self: "new"
            return ("old", demand_call(ns['take-fast'], Other(), 1))

        Settled.__next__ = old_next
        wr = weakref.ref(old_next)
        del old_next

        self.assertEqual(
            await ns['take-fast'](Settled(), 2), ["warm", "warm"])
        armed.append(True)
        self.assertEqual(
            await ns['take-fast'](Settled(), 1), [("old", [7])])
        self.assertIsNone(wr())
        self.assertEqual(await ns['take-fast'](Settled(), 1), ["new"])


    async def test_class_step_hands_out_awaitables(self):
        ns = await self.load()
        Wrap = ns['Wrap']
        AsyncWrap = ns['AsyncWrap']

        async def five():
            return 5

        async def defers(n):
            return await ns['make-defers'](n)

        async def coroutines(n):
            return [five() for _ in range(n)]

        steps = [
            ("list", lambda d: ns['collect'](iter(d))),
            ("for-each", lambda d: ns['collect'](Wrap(iter(d)))),
            ("next", lambda d: ns['take-fast'](Wrap(iter(d)), _RUN)),
            ("send", lambda d: ns['send-all'](Wrap(iter(d)), range(_RUN))),
            ("async for-each",
             lambda d: ns['collect-some'](AsyncWrap(iter(d)), _RUN)),
            ("async next",
             lambda d: ns['take-fast'](AsyncWrap(iter(d)), _RUN)),
        ]
        for make in (defers, coroutines):
            for name, step in steps:
                with self.subTest(name, element=make.__name__):
                    elements = await make(_RUN)
                    try:
                        self.assertEqual(await step(elements), elements)
                    finally:
                        for e in elements:
                            e.close()


# The end.
