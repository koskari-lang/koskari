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
tests.reproducers.test_transform_exhaustion

A transform stepped by a for-each in Koskari stays ended once it has
reported its end, and does not read its source again, even when the
source would yield more

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

import unittest

import pytest

from koskari.module import load_module_source_async, new_module


pytestmark = pytest.mark.phase_reproducers


SRC = """
(import-from koskari.itertools
  accumulate batched chain compress dropwhile filterfalse islice
  pairwise starmap takewhile zip-longest)

def collect [it]:
    var out (list)
    for-each [v it]:
        (out.append v)
    out

def always [x] True

def never [x] False

def join [a b] f"{a} {b}"

def make-map [src] (map join src #["one" "one" "one" "one"])
def make-filter [src] (filter always src)
def make-filterfalse [src] (filterfalse never src)
def make-zip [src] (zip src #[1 2 3 4])
def make-compress [src] (compress src #[1 1 1 1])
def make-accumulate [src] (accumulate src)
def make-batched [src] (batched src 2)
def make-dropwhile [src] (dropwhile never src)
def make-takewhile [src] (takewhile always src)
def make-starmap [src] (starmap join (zip src #["one" "one" "one" "one"]))
def make-islice [src] (islice src 8)
def make-pairwise [src] (pairwise src)
def make-chain [src] (chain src #["tacos"])
def make-zip-longest [src] (zip-longest src #[1 2 3])
"""


class ReturningAsync:
    """
    An async iterator that ends after pizza and beer, yields tacos and
    pizza when asked again, and then ends for good. steps counts every
    time it is asked.
    """

    def __init__(self):
        self.first = ["pizza", "beer"]
        self.later = ["tacos", "pizza"]
        self.ended = False
        self.steps = 0

    def __aiter__(self):
        return self

    async def __anext__(self):
        self.steps += 1
        if self.first:
            return self.first.pop(0)
        if not self.ended:
            self.ended = True
            raise StopAsyncIteration
        if self.later:
            return self.later.pop(0)
        raise StopAsyncIteration


class TestTransformExhaustionInKoskari(unittest.IsolatedAsyncioTestCase):

    async def asyncSetUp(self):
        module = new_module("transform_exhaustion")
        vars(module)["__file__"] = "<transform_exhaustion>"
        await load_module_source_async(module, SRC)
        self.v = vars(module)

    async def check_ends(self, make, expected):
        src = ReturningAsync()
        transform = await self.v[make](src)
        collect = self.v["collect"]
        self.assertEqual(await collect(transform), expected)
        asked = src.steps
        self.assertEqual(await collect(transform), [])
        self.assertEqual(src.steps, asked)

    async def test_map(self):
        await self.check_ends("make-map", ["pizza one", "beer one"])

    async def test_filter(self):
        await self.check_ends("make-filter", ["pizza", "beer"])

    async def test_filterfalse(self):
        await self.check_ends("make-filterfalse", ["pizza", "beer"])

    async def test_zip(self):
        await self.check_ends("make-zip", [("pizza", 1), ("beer", 2)])

    async def test_compress(self):
        await self.check_ends("make-compress", ["pizza", "beer"])

    async def test_accumulate(self):
        await self.check_ends("make-accumulate", ["pizza", "pizzabeer"])

    async def test_batched(self):
        await self.check_ends("make-batched", [("pizza", "beer")])

    async def test_dropwhile(self):
        await self.check_ends("make-dropwhile", ["pizza", "beer"])

    async def test_takewhile(self):
        await self.check_ends("make-takewhile", ["pizza", "beer"])

    async def test_starmap(self):
        await self.check_ends("make-starmap", ["pizza one", "beer one"])

    async def test_islice(self):
        await self.check_ends("make-islice", ["pizza", "beer"])

    async def test_pairwise(self):
        await self.check_ends("make-pairwise", [("pizza", "beer")])

    async def test_chain(self):
        await self.check_ends("make-chain", ["pizza", "beer", "tacos"])

    async def test_zip_longest(self):
        await self.check_ends(
            "make-zip-longest", [("pizza", 1), ("beer", 2), (None, 3)])


# The end.
