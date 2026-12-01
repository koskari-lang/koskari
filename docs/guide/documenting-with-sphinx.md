# Documenting a Koskari project with Sphinx

Generate API pages for Koskari modules with Sphinx. Functions, classes,
macros, and layouts are documented from their docstrings, and every
binding of a name is shown together under that name.

## Setup

Install Koskari with its Sphinx extra, and load the extension beside
autodoc in `conf.py`:

```bash
pip install 'koskari[sphinx]'
```

```python
extensions = [
    'sphinx.ext.autodoc',
    'koskari.extras.sphinx',
]
```

The modules to document must be importable by the build, as for any
autodoc project: install the package into the build environment, or put
its directory on `sys.path` in `conf.py`. Importing Koskari installs the
hook that loads `.ki` files, so a `.ki` module needs nothing further.

## The `kos-module` directive

`kos-module` takes a module's dotted name and documents it:

```rst
.. kos-module:: myapp.forms
```

In a MyST page, wrap it in an `eval-rst` block.

A name in a Koskari module can be bound more than once: bare as a
function or class, as `compile/NAME` for a macro, and as `layout/NAME`
for a layout. `kos-module` gathers those bindings under the one name and
shows each as a facet, labelled with the binding it documents.

Given this module:

```koskari
"""
Sample forms for a documentation build
"""

(declare-exports greet shout report Greeting GreetingError)


class GreetingError [ValueError]:
  """ Raised when there is nobody to greet """


class Greeting []:
  """ A greeting held for later """

  def __init__ [self name]:
    (set-attr self name name)


def greet [name punctuation: "!"]:
  """
  Return a greeting for name

  :param name: who to greet
  :param punctuation: what to end with
  """

  (str "hello " name punctuation)


def shout [text]:
  """
  Return text in upper case
  """

  (text.upper)


syntax shout:
  """
  At a call head, shout its argument without evaluating a call to the
  function when the argument is a string literal
  """

  syntax-rules []:
    case (shout text):
      (call shout text)


var layout/report layout/inline-block
```

the page reads:

```text
Forms and functions
    greet
        sampleforms.greet(name, punctuation='!')
            Return a greeting for name
            Parameters: name, punctuation
    report
        layout/report
            the layout's description and example
    shout
        sampleforms.shout(text)
            Return text in upper case
        compile/shout
            At a call head, shout its argument ...
            Accepts: (shout text)
Types
    Greeting
        class sampleforms.Greeting(name)
Exceptions
    GreetingError
        exception sampleforms.GreetingError
```

`shout` is one entry with two facets, the function and the macro. A
macro's facet lists the patterns it accepts; a layout's lists its peer
blocks.

A name is placed by its runtime binding: a class under Types, an
exception under Exceptions, and anything else, a name with no runtime
binding included, under Forms and functions. An empty section is left
out.

## What gets documented

A module that declares its exports is documented by them.
[`declare-exports`](../reference/macros/compile-declare-exports.md) names features, and
each feature brings every binding it has, so `(declare-exports shout)`
documents both `shout` and `compile/shout`.

A module with no declared exports is documented by everything it holds
except dunder names, leaving out a function or class that was defined in
another module. A macro or layout imported from another module cannot be
told apart from one defined here and is documented too. Declare exports
to control the page exactly.

## Docstrings

Docstrings are read as reStructuredText, as autodoc reads Python's.
Field lists such as `:param name:` render as parameter tables, and an
example belongs in a literal block:

```koskari
def double [n]:
  """
  Return n twice over.

  Example::

    (double 4)   ; 8
  """

  (* n 2)
```

## `kos-module` or `automodule`

`automodule` documents a Koskari module's functions and classes, and
suits a module that defines nothing else. It cannot document a binding
whose name is not a Python identifier: a `compile/NAME` or `layout/NAME`
binding draws a warning and is left off the page. Use `kos-module` for
any module that defines macros or layouts.

**See also:** [Packaging an installed command](packaging.md),
[Name resolution and prefixes](name-resolution-and-prefixes.md)
