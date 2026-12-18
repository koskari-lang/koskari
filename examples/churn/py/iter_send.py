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
churn_iter_send benchmark: a generator stepped by a send per value

The kernel sends each value into an accumulating generator with
iter-send and takes the running total back.  The Python variant is the
same generator stepped through its send method.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

from ki import iter_send as _ki
from registry import Benchmark


MASK32 = 0xffffffff


def accumulate():
    total = 0
    while True:
        total = (total * 31 + (yield total)) & MASK32


def churn_iter_send(n):
    it = accumulate()
    next(it)
    acc = 0
    for i in range(n):
        acc = it.send(i)
    return acc


BENCHMARK = Benchmark(
    name="iter_send",
    runs=400,
    args=(20000,),
    py=churn_iter_send,
    ki=_ki.churn_iter_send,
    tags=("generator",),
)


# The end.
