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
churn_yieldfrom_gen benchmark: yield-from over a generator and a map

A chain of generators three deep, each delegating to the next, and one
delegating to a map, each consumed in full.  The Python variant is the
same chain with yield from.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

from ki import yieldfrom_gen as _ki
from registry import Benchmark


MASK32 = 0xffffffff


def leaf(n):
    for i in range(n):
        yield i


def middle(n):
    yield from leaf(n)


def outer(n):
    yield from middle(n)


def bump(x):
    return x + 1


def mapped(n):
    yield from map(bump, range(n))


def churn_yieldfrom_gen(n=64):
    acc = 0
    for _ in range(n):
        for v in outer(n):
            acc = (acc * 31 + v) & MASK32
        for v in mapped(n):
            acc = (acc * 31 + v) & MASK32
    return acc


BENCHMARK = Benchmark(
    name="yieldfrom_gen",
    runs=400,
    args=(64,),
    py=churn_yieldfrom_gen,
    ki=_ki.churn_yieldfrom_gen,
    tags=("generator",),
)


# The end.
