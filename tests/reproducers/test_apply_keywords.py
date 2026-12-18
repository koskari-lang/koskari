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
tests.reproducers.test_apply_keywords

The keywords apply and demand-apply pass to a Python function are the
items of the dict they are given, as Python's f(**d) reads them, for a
dict subclass whose storage does not hold them too

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""


import unittest

import pytest

from koskari.lib import apply, demand_call
from koskari.module import load_module_source_async, new_module


pytestmark = pytest.mark.phase_reproducers


SRC = """
def apply-it [f d]:
    (apply f #[] d)

def apply-collected [f d]:
    (apply f (none-of) d)

def none-of []:
    for-each [x #[]]:
        yield x

def demand-apply-it [f d]:
    (demand-apply f #() d)
"""


class Relayed(dict):
    """
    A dict whose items are not in its own storage
    """

    def __iter__(self):
        return iter(self.keys())


    def __getitem__(self, key):
        return key.upper()


    def keys(self):
        return ['a', 'b']


def keywords(**kwds):
    return kwds


class TestApplyKeywords(unittest.IsolatedAsyncioTestCase):

    async def load(self):
        module = new_module('apply_keywords')
        vars(module)['__file__'] = '<apply_keywords>'
        await load_module_source_async(module, SRC)
        return vars(module)


    def check(self, ns, given):
        expect = keywords(**given)
        self.assertTrue(expect)
        self.assertEqual(apply(keywords, (), given), expect)
        for form in ('apply-it', 'apply-collected', 'demand-apply-it'):
            with self.subTest(form=form):
                self.assertEqual(
                    demand_call(ns[form], keywords, given), expect)


    async def test_a_dict_that_relays_its_reads(self):
        self.check(await self.load(), Relayed())


    async def test_a_module_namespace(self):
        ns = await self.load()
        self.check(ns, ns)


# The end.
