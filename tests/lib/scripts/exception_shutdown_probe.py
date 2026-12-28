# This library is free software; you can redistribute it and/or modify
# it under the terms of the GNU General Public License as published by
# the Free Software Foundation; either version 3 of the License, or
# (at your option) any later version.
#
# This library is distributed in the hope that it will be useful,
# but WITHOUT ANY WARRANTY; without even the implied warranty of
# MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the GNU
# General Public License for more details.
#
# You should have received a copy of the GNU General Public License
# along with this library; if not, see <http://www.gnu.org/licenses/>.


"""
A probe run as its own process by tests/lib/test_lib_shutdown.py: a
finalizer that runs in the interpreter's last collection, after the
module dict of koskari.lib has been emptied, and raises and catches
through Koskari functions it holds itself. Each operation reaches one
of the exception classes koskari.lib creates. The operation named on
the command line is run from the finalizer and its outcome is written
to stderr as "ok REPR" or "raised REPR".

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""


import asyncio
import contextvars
import os
import sys
import types

import koskari.lib as kl
from koskari.module import load_module_source_async, new_module


SRC = """
(define [catcher exc-class]
  (try (raise (exc-class "pizza")) [[e exc-class] "caught"]))

(define [escape invoke]
  (call/cc (lambda [k] (invoke k "beer") "not reached")))

(define [capture box x]
  (call/cc (lambda [k] (set! (item box 0) k) x)))

(define [waiter aw] (await aw))
"""


@types.coroutine
def one_step():
    yield "suspended"
    return "woken"


class Suspender:

    def __await__(self, one_step=one_step):
        return one_step()


def invoke(fn, *args):
    return fn(*args)


def load():
    module = new_module("shutdown_probe")
    vars(module)["__file__"] = "<shutdown_probe>"
    asyncio.run(load_module_source_async(module, SRC, layout=False))
    return vars(module)


MOD = load()
K = dict(demand=kl.demand, repr=repr, type=type, invoke=invoke,
         Suspender=Suspender, ValueError=ValueError,
         BaseException=BaseException, catcher=MOD["catcher"],
         escape=MOD["escape"], capture=MOD["capture"],
         waiter=MOD["waiter"])


def op_catch(K=K):
    return K['demand'](K['catcher'])(K['ValueError'])


def op_apply(K=K):
    return K['demand'](K['escape'])(K['invoke'])


def op_dead(K=K):
    box = [None]
    K['demand'](K['capture'])(box, "tacos")
    try:
        box[0]("tacos")
    except K['BaseException'] as exc:
        return K['type'](exc).__name__


def op_sync(K=K):
    try:
        K['demand'](K['waiter'])(K['Suspender']())
    except K['BaseException'] as exc:
        return K['type'](exc).__name__


class Holder:
    """
    A self-referencing object whose finalizer runs the probed operation
    in the interpreter's last collection
    """

    def __init__(self, fn):
        self.me = self
        self.fn = fn

    def __del__(self, write=os.write, K=K):
        try:
            result = self.fn()
        except K['BaseException'] as exc:
            write(2, ("raised " + K['repr'](exc)).encode())
        else:
            write(2, ("ok " + K['repr'](result)).encode())


if __name__ == "__main__":
    FN = globals()["op_" + sys.argv[1]]
    VAR = contextvars.ContextVar("holder")
    VAR.set(Holder(FN))
    del kl


# The end.
