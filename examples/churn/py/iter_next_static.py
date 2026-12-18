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
churn_iter_next_static benchmark: next over built-in Python iterators

The kernel takes one element per step from a Python range iterator,
with the one-argument next, and from a list iterator, with the
two-argument next.  The Python variant is the same loop.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

from ki import iter_next_static as _ki
from registry import Benchmark


MASK32 = 0xffffffff


def churn_iter_next_static(n):
    it = iter(range(n))
    items = iter(list(range(n)))
    acc = 0
    for _ in range(n):
        acc = (acc * 31 + next(it) + next(items, 0)) & MASK32
    return acc


BENCHMARK = Benchmark(
    name="iter_next_static",
    runs=400,
    args=(20000,),
    py=churn_iter_next_static,
    ki=_ki.churn_iter_next_static,
    tags=("generator",),
)


# The end.
