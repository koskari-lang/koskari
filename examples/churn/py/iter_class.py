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
churn_iter_class benchmark: iterators written as classes

The kernel steps a class through __next__, another through __anext__,
and sends into a third, one method call per element.  The Python
variant steps the same classes, the async one through a coroutine it
runs itself.

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

from ki import iter_class as _ki
from registry import Benchmark


MASK32 = 0xffffffff


class Count:

    def __init__(self, limit):
        self.n = 0
        self.limit = limit


    def __iter__(self):
        return self


    def __next__(self):
        if self.n >= self.limit:
            raise StopIteration()
        self.n += 1
        return self.n


    def send(self, value):
        return self.n + value


class AsyncCount:

    def __init__(self, limit):
        self.n = 0
        self.limit = limit


    def __aiter__(self):
        return self


    async def __anext__(self):
        if self.n >= self.limit:
            raise StopAsyncIteration()
        self.n += 1
        return self.n


async def fold_async(n, acc):
    async for v in AsyncCount(n):
        acc = (acc * 31 + v) & MASK32
    return acc


def churn_iter_class(n):
    acc = 0
    for v in Count(n):
        acc = (acc * 31 + v) & MASK32
    step = fold_async(n, acc)
    try:
        step.send(None)
    except StopIteration as done:
        acc = done.value
    it = Count(n)
    for i in range(n):
        acc = (acc * 31 + it.send(i)) & MASK32
    return acc


BENCHMARK = Benchmark(
    name="iter_class",
    runs=400,
    args=(20000,),
    py=churn_iter_class,
    ki=_ki.churn_iter_class,
    tags=("generator",),
)


# The end.
