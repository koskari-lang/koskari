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
churn_gen_from_py benchmark: a generator stepped by a Python for loop

The kernel hands a Koskari generator to a Python function that sums its
elements with a for loop, so each step enters the generator from
Python.  The Python variant hands the same function a Python generator.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

from ki import gen_from_py as _ki
from registry import Benchmark


MASK32 = 0xffffffff


def consume(gen):
    acc = 0
    for v in gen:
        acc = (acc + v) & MASK32
    return acc


def counted(n):
    for i in range(n):
        yield i


def churn_gen_from_py(n, consume):
    return consume(counted(n))


BENCHMARK = Benchmark(
    name="gen_from_py",
    runs=400,
    args=(20000, consume),
    py=churn_gen_from_py,
    ki=_ki.churn_gen_from_py,
    tags=("generator",),
)


# The end.
