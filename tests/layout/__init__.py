


from textwrap import dedent

import koskari.compile.specials as _koskari_compile_specials  # noqa: F401
import koskari.layout as _koskari_layout  # noqa: F401
from koskari.bootstrap import _BUILTIN_REGISTRY
from koskari.layout import IndentAwareStream, LayoutReader
from koskari.reader import source_str


def parse_layout(src_str, **defns):

    builtins = dict(_BUILTIN_REGISTRY)
    builtins.update(defns)

    reader = LayoutReader(builtins)

    # a raw reader is deliberately bare; opt in to the pragma-gated
    # surfaces the layout tests exercise
    reader.set_layout_modes(layout_decorators=True)

    stream = IndentAwareStream.from_source(
        source_str(dedent(src_str), '<unittest>'))
    return reader.read(stream)


# The end.
