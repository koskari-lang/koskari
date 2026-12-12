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
churn_list_literal benchmark: list literals of constants, expressions
and a splat.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

from ki import list_literal as _ki
from registry import Benchmark


MASK32 = 0xFFFFFFFF


def churn_list_literal(n, x=1):
    acc = 0
    pair = (3, 5)
    for i in range(n):
        mixed = [x, 1, i]
        run = [1, 2, 3, 4, 5, 6, 7, 8, 9, 10, 11, 12, i]
        spread = [0, *pair, i, 7]
        x = (x * 1664525 + len(mixed) + len(run) + len(spread)) & MASK32
        acc ^= x ^ run[12] ^ spread[3] ^ mixed[2]
    return acc & MASK32


BENCHMARK = Benchmark(
    name="list_literal",
    runs=20,
    args=(200_000, 1),
    py=churn_list_literal,
    ki=_ki.churn_list_literal,
    tags=("alloc",),
)


# The end.
