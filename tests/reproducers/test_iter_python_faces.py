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
tests.reproducers.test_iter_python_faces

Full-stack reproducer: what Python's for, next and async for are
given by a class written in Koskari, for each thing its __iter__ or
__aiter__ may return, beside what Koskari's own for-each is given.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""


import os
import unittest

import pytest

from koskari.module import init_module, load_module_async, new_module


pytestmark = pytest.mark.phase_reproducers

_SCRIPT = os.path.join(
    os.path.dirname(__file__), 'scripts', 'iter_python_faces.ki')


def py_gen():
    yield 1
    yield 2


async def py_agen():
    yield 1
    yield 2


def py_list_iter():
    return iter([1, 2])


async def async_list(obj):
    return [x async for x in obj]


def returned(ns):
    """
    Each thing a method may return, by name: a function making one,
    and which of Python's protocols the thing itself answers to

    :param ns: the loaded script's namespace
    :return: a dict of name to (make, 'sync' or 'async')
    """

    return {
        'koskari generator': (ns['gen'], 'async'),
        'koskari map': (ns['mapped'], 'async'),
        'sync class iterator': (ns['SyncIt'], 'sync'),
        'async class iterator': (ns['AsyncIt'], 'async'),
        'python list iterator': (py_list_iter, 'sync'),
        'python generator': (py_gen, 'sync'),
        'python async generator': (py_agen, 'async'),
    }


class TestIterPythonFaces(unittest.IsolatedAsyncioTestCase):
    """
    Iteration of a Koskari class by Python and by Koskari
    """

    async def load(self):
        mod = new_module('tests.reproducers.iter_python_faces')
        init_module(mod, os.path.abspath(_SCRIPT))
        await load_module_async(mod)
        return vars(mod)


    async def test_a_generator_or_map_handed_to_python(self):
        # python's for goes through an Iterator, and its async for
        # takes the object itself, which is no sync iterator
        ns = await self.load()

        async def made(name):
            got = ns[name]()
            return got if name == 'gen' else await got

        for name in ('gen', 'mapped'):
            with self.subTest(made=name):
                self.assertEqual(
                    type(iter(await made(name))).__name__, 'Iterator')
                self.assertEqual(list(await made(name)), [1, 2])
                self.assertEqual(await async_list(await made(name)), [1, 2])
                with self.assertRaises(TypeError):
                    next(await made(name))


    async def test_a_class_iterator_handed_to_python(self):
        # a class answers to the protocol whose methods it wrote
        ns = await self.load()
        self.assertEqual(list(ns['SyncIt']()), [1, 2])
        self.assertEqual(next(ns['SyncIt']()), 1)
        with self.assertRaises(TypeError):
            await async_list(ns['SyncIt']())

        self.assertEqual(await async_list(ns['AsyncIt']()), [1, 2])
        with self.assertRaises(TypeError):
            list(ns['AsyncIt']())
        with self.assertRaises(TypeError):
            next(ns['AsyncIt']())


    async def test_a_generator_method_for_python(self):
        ns = await self.load()
        self.assertEqual(list(ns['IterGenFn']()), [1, 2])
        self.assertEqual(
            type(iter(ns['IterGenFn']())).__name__, 'Iterator')
        with self.assertRaises(TypeError):
            await async_list(ns['IterGenFn']())

        self.assertEqual(await async_list(ns['AiterGenFn']()), [1, 2])
        with self.assertRaises(TypeError):
            list(ns['AiterGenFn']())


    async def test_what_iter_returns_for_python(self):
        # python's for takes a sync iterator from __iter__ and refuses
        # anything else, a Koskari generator or map among them; the
        # class has no __aiter__ for an async for
        ns = await self.load()
        for name, (make, protocol) in returned(ns).items():
            with self.subTest(returned=name):
                obj = ns['IterGives'](make)
                if protocol == 'sync':
                    self.assertEqual(list(obj), [1, 2])
                else:
                    with self.assertRaisesRegex(TypeError, "non-iterator"):
                        list(obj)
                with self.assertRaises(TypeError):
                    await async_list(ns['IterGives'](make))


    async def test_what_aiter_returns_for_python(self):
        # python's async for takes an async iterator from __aiter__
        # and refuses a sync one; the class has no __iter__ for a for
        ns = await self.load()
        for name, (make, protocol) in returned(ns).items():
            with self.subTest(returned=name):
                obj = ns['AiterGives'](make)
                if protocol == 'async':
                    self.assertEqual(await async_list(obj), [1, 2])
                else:
                    with self.assertRaises(TypeError):
                        await async_list(obj)
                with self.assertRaises(TypeError):
                    list(ns['AiterGives'](make))


    async def test_koskari_takes_what_either_method_returns(self):
        # an iterator of either protocol, from either method
        ns = await self.load()
        collect = ns['collect']
        self.assertEqual(await collect(ns['IterGenFn']()), [1, 2])
        self.assertEqual(await collect(ns['AiterGenFn']()), [1, 2])
        for name, (make, _protocol) in returned(ns).items():
            for cls in ('IterGives', 'AiterGives'):
                with self.subTest(returned=name, method=cls):
                    self.assertEqual(
                        await collect(ns[cls](make)), [1, 2])


    async def test_what_is_no_iterator_is_refused_by_both(self):
        ns = await self.load()

        def a_list():
            return [1, 2]

        with self.assertRaises(TypeError):
            list(ns['IterGives'](a_list))
        with self.assertRaises(TypeError):
            await async_list(ns['AiterGives'](a_list))
        for cls in ('IterGives', 'AiterGives'):
            with self.subTest(method=cls):
                with self.assertRaises(TypeError):
                    await ns['collect'](ns[cls](a_list))


# The end.
