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
tests.reproducers.test_resolution_coffee

The coffee resolution mode through the layout reader and the macro
layer: a write goes to the nearest enclosing declaration of its name,
short of the module, and with none it is a declaration in the scope it
is written in

:author: Christopher O'Brien <obriencj@gmail.com>
:license: GNU General Public License v3
"""

import unittest

import pytest

from koskari.module import load_module_source_async, new_module


pytestmark = pytest.mark.phase_reproducers


COFFEE = "(pragma [compiler/resolution 'coffee])\n"


async def load(name, src):
    module = new_module(name)
    vars(module)["__file__"] = f"<{name}>"
    await load_module_source_async(module, src)
    return vars(module)


class TestCoffeeFullStack(unittest.IsolatedAsyncioTestCase):

    async def test_var_under_when_in_a_let(self):
        src = COFFEE + """
var q "module q"
def order []:
    let [[y 1]]:
        when True:
            var q "pizza"
            set! q "beer"
    q
var result (order)
"""
        ns = await load("coffee_var_under_when", src)
        self.assertEqual(ns["result"], "module q")
        self.assertEqual(ns["q"], "module q")


    async def test_global_var_under_when_written_from_a_let(self):
        src = COFFEE + """
var g "pizza"
def order []:
    when True:
        global var g
        let [[y 1]]:
            set! g "tacos"
    g
var result (order)
"""
        ns = await load("coffee_global_under_when", src)
        self.assertEqual(ns["result"], "tacos")
        self.assertEqual(ns["g"], "tacos")


    async def test_the_two_shapes_in_the_default_mode(self):
        src = """
var q "module q"
var g "pizza"
def first []:
    let [[y 1]]:
        when True:
            var q "pizza"
            set! q "beer"
    q
def second []:
    when True:
        global var g
        let [[y 1]]:
            set! g "tacos"
    g
var result #((first) (second))
"""
        ns = await load("coffee_default_twins", src)
        self.assertEqual(tuple(ns["result"]), ("module q", "tacos"))


    async def test_code_with_no_var(self):
        src = COFFEE + """
def count-toppings [toppings]:
    set! total 0
    for-each [topping toppings]:
        when (!= topping "beer"):
            set! total (+ total 1)
    total
var result (count-toppings #["pizza" "beer" "tacos"])
"""
        ns = await load("coffee_no_var", src)
        self.assertEqual(ns["result"], 2)


    async def test_class_body_first_write_is_a_class_declaration(self):
        src = COFFEE + """
class Menu []:
    when True:
        set! topping "tacos"
var result Menu.topping
"""
        ns = await load("coffee_class_first_write", src)
        self.assertEqual(ns["result"], "tacos")


    async def test_method_write_leaves_the_class_declaration(self):
        src = COFFEE + """
var topping "pizza"
class Menu []:
    var topping "tacos"
    def order [self]:
        set! topping "beer"
        topping
var result #(((Menu).order) Menu.topping topping)
"""
        ns = await load("coffee_method_write", src)
        self.assertEqual(tuple(ns["result"]), ("beer", "tacos", "pizza"))


    async def test_let_write_in_a_class_body_leaves_the_class_declaration(
            self):
        src = COFFEE + """
var topping "pizza"
class Menu []:
    var topping "tacos"
    let [[y 1]]:
        set! topping "beer"
var result #(Menu.topping topping)
"""
        ns = await load("coffee_class_let_write", src)
        self.assertEqual(tuple(ns["result"]), ("tacos", "pizza"))


    async def test_method_write_goes_to_the_function_around_the_class(self):
        src = COFFEE + """
def kitchen []:
    var topping "pizza"
    class Menu []:
        def order [self]:
            set! topping "beer"
    ((Menu).order)
    topping
var result (kitchen)
"""
        ns = await load("coffee_method_nonlocal", src)
        self.assertEqual(ns["result"], "beer")


    async def test_template_write_goes_to_the_declaration_around_its_use(
            self):
        src = COFFEE + """
(define-syntax bump
  (syntax-rules []
    [(bump n) (set! n (+ n 1))]))

def count [n]:
    let [[y 1]]:
        when True:
            bump n
    n
var result (count 1)
"""
        ns = await load("coffee_template_write", src)
        self.assertEqual(ns["result"], 2)


    async def test_template_write_of_a_module_name_in_a_function(self):
        src = COFFEE + """
var topping "pizza"

(define-syntax swap-topping
  (syntax-rules []
    [(swap-topping x) (set! topping x)]))

def order []:
    swap-topping "beer"
(order)
var result topping
"""
        ns = await load("coffee_template_module_write", src)
        self.assertEqual(ns["result"], "beer")


    async def test_handler_level_var_at_module_level(self):
        src = COFFEE + """
(reset (shift k (begin (var topping "pizza") (k 1))))
var result topping
"""
        ns = await load("coffee_handler_var", src)
        self.assertEqual(ns["result"], "pizza")


# The end.
