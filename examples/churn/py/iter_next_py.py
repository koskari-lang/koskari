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
churn_iter_next_py benchmark: next over a Python iterator and a class

The kernel takes one element per step from a Python range iterator and
from an iterator written as a class, each with next.  The Python
variant is the same loop over the same range and an equivalent class.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

from ki import iter_next_py as _ki
from registry import Benchmark


MASK32 = 0xffffffff


class Count:
    """
    An endless counting iterator
    """

    def __init__(self):
        self.n = 0


    def __iter__(self):
        return self


    def __next__(self):
        self.n += 1
        return self.n


def churn_iter_next_py(n):
    it = iter(range(n))
    c = Count()
    acc = 0
    for _ in range(n):
        acc = (acc * 31 + next(it) + next(c)) & MASK32
    return acc


BENCHMARK = Benchmark(
    name="iter_next_py",
    runs=400,
    args=(20000,),
    py=churn_iter_next_py,
    ki=_ki.churn_iter_next_py,
    tags=("generator",),
)


# The end.
