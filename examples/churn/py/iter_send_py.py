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
churn_iter_send_py benchmark: a Python generator stepped by a send per
value

The kernel sends each value into a Python generator with iter-send,
which reaches it through its send method.  The Python variant steps the
same generator the same way.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

from ki import iter_send_py as _ki
from registry import Benchmark


MASK32 = 0xffffffff


def accumulate():
    total = 0
    while True:
        total = (total * 31 + (yield total)) & MASK32


def churn_iter_send_py(n, make):
    it = make()
    next(it)
    acc = 0
    for i in range(n):
        acc = it.send(i)
    return acc


BENCHMARK = Benchmark(
    name="iter_send_py",
    runs=400,
    args=(20000, accumulate),
    py=churn_iter_send_py,
    ki=_ki.churn_iter_send_py,
    tags=("generator",),
)


# The end.
