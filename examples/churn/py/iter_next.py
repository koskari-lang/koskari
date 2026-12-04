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
churn_iter_next benchmark: a generator stepped by a next per value

The kernel takes each element of a counting generator with next.  The
Python variant is the same generator and the builtin next.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

from ki import iter_next as _ki
from registry import Benchmark


MASK32 = 0xffffffff


def count_up():
    i = 0
    while True:
        yield i
        i += 1


def churn_iter_next(n):
    it = count_up()
    acc = 0
    for _ in range(n):
        acc = (acc * 31 + next(it)) & MASK32
    return acc


BENCHMARK = Benchmark(
    name="iter_next",
    runs=400,
    args=(20000,),
    py=churn_iter_next,
    ki=_ki.churn_iter_next,
    tags=("generator",),
)


# The end.
