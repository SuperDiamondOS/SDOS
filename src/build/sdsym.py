#!/usr/bin/env python3
"""SDSYM: SDOS debug symbol files, generated from a unit's linked ELF (DWARF).

Usage: sdsym.py ELF OUTPUT IMAGE_PATH ARCH

The format is line-oriented UTF-8 text so it can be read on SDOS itself
(TERM/TOOLS/SYMLOOK.BIN) as easily as on a host. Every record is one line,
fields are separated by single tabs, numbers are hexadecimal without 0x unless
noted. Lines starting with '#' are comments. Sections appear in this order:

  SDSYM 1                         magic and format version
  image  <path on SDOS>           e.g. /SDOS/PROGRAMS/SDPYTHON/BIN/PYTHON.BIN
  arch   <i686|x86_64|arm32>
  relocatable <0|1>               1: addresses are offsets from the load base
                                  printed in crash reports (add it yourself)
  [files]   F <id> <source path>
  [types]   T <id> <kind> <size> <name> [<target type id>]
            M <struct id> <byte offset> <member type id> <name>   (members)
            K <enum id> <value (decimal)> <name>                  (enumerators)
            A <array id> <element count (decimal, -1 unknown)>    (dimensions)
            kinds: base pointer struct union class enum typedef array const
                   volatile restrict function
  [symbols] S <address> <size> <FUNC|OBJECT|NOTYPE|SECTION|FILE> <GLOBAL|LOCAL|WEAK> <name>
  [functions]
            FN <low> <high> <file id>:<line> <return type id|-> <name>
            P  <type id|-> <location> <file id>:<line> <name>     (parameter)
            V  <type id|-> <location> <file id>:<line> <name>     (local variable)
            B  <low> <high>                                       (lexical block start)
            BE                                                    (block end)
            IN <low> <high> <call file id>:<line> <name>          (inlined call)
  [globals] G <address|-> <size> <type id|-> <file id>:<line> <name> [static]
  [lines]   L <address> <file id> <line (decimal)> <column (decimal)>

Locations are DWARF expressions rendered as text, e.g. "fbreg -20" (frame base
relative), "addr 1f40", "breg rsp+8", "reg rdi", or "list" followed by indented
"R <low> <high> <expression>" lines when a variable moves between registers.
Type ids are DIE offsets. Missing information is written as '-'.
"""
import sys, os, re
from elftools.elf.elffile import ELFFile
from elftools.dwarf.descriptions import describe_DWARF_expr
from elftools.dwarf.locationlists import LocationParser, LocationEntry, BaseAddressEntry

# DWARF register numbers -> names (System V psABI numbering).
REGISTERS = {
    'x86_64': ['rax', 'rdx', 'rcx', 'rbx', 'rsi', 'rdi', 'rbp', 'rsp'] + [f'r{i}' for i in range(8, 16)] + ['rip'],
    'i686': ['eax', 'ecx', 'edx', 'ebx', 'esp', 'ebp', 'esi', 'edi', 'eip'],
    'arm32': [f'r{i}' for i in range(13)] + ['sp', 'lr', 'pc'],
}
REGISTER_OP = re.compile(r'DW_OP_(b?)reg(?:x)?(\d+) \([^)]*\)(?:: (-?\d+))?')

TYPE_TAGS = {
    'DW_TAG_base_type': 'base', 'DW_TAG_pointer_type': 'pointer', 'DW_TAG_structure_type': 'struct',
    'DW_TAG_union_type': 'union', 'DW_TAG_class_type': 'class', 'DW_TAG_enumeration_type': 'enum',
    'DW_TAG_typedef': 'typedef', 'DW_TAG_array_type': 'array', 'DW_TAG_const_type': 'const',
    'DW_TAG_volatile_type': 'volatile', 'DW_TAG_restrict_type': 'restrict',
    'DW_TAG_subroutine_type': 'function', 'DW_TAG_reference_type': 'pointer',
}


def text(value):
    if isinstance(value, bytes):
        value = value.decode('utf-8', 'replace')
    return str(value).replace('\t', ' ').replace('\n', ' ')


class Writer:
    def __init__(self, elf, arch, image):
        self.elf = elf
        self.arch = arch
        self.image = image
        self.dwarf = elf.get_dwarf_info() if elf.has_dwarf_info() else None
        self.files, self.file_ids = [], {}
        self.types, self.functions, self.globals, self.lines = [], [], [], []
        self.loclists = None
        if self.dwarf:
            try:
                self.loclists = LocationParser(self.dwarf.location_lists())
            except Exception:
                self.loclists = None

    def file_id(self, path):
        if path not in self.file_ids:
            self.file_ids[path] = len(self.files) + 1
            self.files.append(path)
        return self.file_ids[path]

    # ---- DWARF helpers -------------------------------------------------
    def cu_files(self, cu):
        """File index -> global file id for this CU's line program."""
        program = self.dwarf.line_program_for_CU(cu)
        table = {}
        if not program:
            return table, program
        version = program.header['version']
        directories = [text(d) for d in program.header['include_directory']]
        comp_dir = text(cu.get_top_DIE().attributes.get('DW_AT_comp_dir').value) if 'DW_AT_comp_dir' in cu.get_top_DIE().attributes else ''
        for index, entry in enumerate(program.header['file_entry']):
            name = text(entry.name)
            dir_index = entry.dir_index
            if version >= 5:
                directory = directories[dir_index] if dir_index < len(directories) else ''
            else:
                directory = directories[dir_index - 1] if 0 < dir_index <= len(directories) else comp_dir
            path = name if name.startswith('/') else os.path.normpath(os.path.join(directory, name)) if directory else name
            path = os.path.relpath(path, comp_dir) if comp_dir and path.startswith(comp_dir + '/') else path
            table[index if version >= 5 else index + 1] = self.file_id(path)
        return table, program

    def ref(self, die, attribute='DW_AT_type'):
        attr = die.attributes.get(attribute)
        if not attr:
            return None
        if attr.form in ('DW_FORM_ref_addr', 'DW_FORM_ref_sig8'):
            return attr.value
        return attr.value + die.cu.cu_offset

    def type_id(self, die):
        target = self.ref(die)
        return '-' if target is None else format(target, 'x')

    def name(self, die):
        attr = die.attributes.get('DW_AT_name')
        if attr:
            return text(attr.value)
        for origin in ('DW_AT_abstract_origin', 'DW_AT_specification'):
            if origin in die.attributes:
                try:
                    return self.name(die.get_DIE_from_attribute(origin))
                except Exception:
                    pass
        return '-'

    def decl(self, die, files):
        file_attr = die.attributes.get('DW_AT_decl_file')
        line_attr = die.attributes.get('DW_AT_decl_line')
        if not file_attr and 'DW_AT_abstract_origin' in die.attributes:
            try:
                return self.decl(die.get_DIE_from_attribute('DW_AT_abstract_origin'), files)
            except Exception:
                pass
        file_id = files.get(file_attr.value, 0) if file_attr else 0
        return f'{file_id}:{line_attr.value if line_attr else 0}'

    def pc_range(self, die):
        low = die.attributes.get('DW_AT_low_pc')
        high = die.attributes.get('DW_AT_high_pc')
        if not low or not high:
            return None
        start = low.value
        end = high.value if high.form == 'DW_FORM_addr' else start + high.value
        return start, end

    def expression(self, expr, die):
        try:
            rendered = describe_DWARF_expr(expr, die.cu.structs, die.cu.cu_offset)
        except Exception:
            return 'expr ' + ''.join(format(b, '02x') for b in expr)
        names = REGISTERS.get(self.arch, [])

        def register(match):
            number = int(match.group(2))
            name = names[number] if number < len(names) else f'r{number}'
            if not match.group(1):
                return 'reg ' + name                  # value is in the register
            offset = int(match.group(3) or 0)
            return f'breg {name}{offset:+d}'           # value at/around register + offset
        rendered = REGISTER_OP.sub(register, rendered.strip())
        if rendered.startswith('(') and rendered.endswith(')'):
            rendered = rendered[1:-1]
        rendered = rendered.replace('DW_OP_', '').replace(': ', ' ').replace(':', '')
        return rendered.replace(';', ',') or '-'

    def location(self, die, base):
        attr = die.attributes.get('DW_AT_location')
        if not attr:
            if 'DW_AT_const_value' in die.attributes:
                return 'const ' + text(die.attributes['DW_AT_const_value'].value), []
            return '-', []
        if attr.form in ('DW_FORM_exprloc', 'DW_FORM_block1', 'DW_FORM_block2', 'DW_FORM_block4', 'DW_FORM_block'):
            return self.expression(attr.value, die), []
        if not self.loclists:
            return 'list?', []
        ranges = []
        try:
            entries = self.loclists.parse_from_attribute(attr, die.cu.header.version, die)
        except Exception:
            return 'list?', []
        current = base or 0
        for entry in entries if isinstance(entries, list) else []:
            if isinstance(entry, BaseAddressEntry):
                current = entry.base_address
            elif isinstance(entry, LocationEntry):
                absolute = getattr(entry, 'is_absolute', False)
                low = entry.begin_offset if absolute else current + entry.begin_offset
                high = entry.end_offset if absolute else current + entry.end_offset
                ranges.append((low, high, self.expression(entry.loc_expr, die)))
        return 'list', ranges

    # ---- walkers -------------------------------------------------------
    def walk_type(self, die):
        kind = TYPE_TAGS[die.tag]
        size = die.attributes['DW_AT_byte_size'].value if 'DW_AT_byte_size' in die.attributes else 0
        target = self.type_id(die)
        record = [f'T\t{die.offset:x}\t{kind}\t{size:x}\t{self.name(die)}' + ('' if target == '-' else f'\t{target}')]
        for child in die.iter_children():
            if child.tag == 'DW_TAG_member':
                attr = child.attributes.get('DW_AT_data_member_location')
                offset = attr.value if attr and isinstance(attr.value, int) else 0
                record.append(f'M\t{die.offset:x}\t{offset:x}\t{self.type_id(child)}\t{self.name(child)}')
            elif child.tag == 'DW_TAG_enumerator':
                value = child.attributes['DW_AT_const_value'].value if 'DW_AT_const_value' in child.attributes else 0
                record.append(f'K\t{die.offset:x}\t{value}\t{self.name(child)}')
            elif child.tag == 'DW_TAG_subrange_type':
                count = -1
                if 'DW_AT_count' in child.attributes and isinstance(child.attributes['DW_AT_count'].value, int):
                    count = child.attributes['DW_AT_count'].value
                elif 'DW_AT_upper_bound' in child.attributes and isinstance(child.attributes['DW_AT_upper_bound'].value, int):
                    count = child.attributes['DW_AT_upper_bound'].value + 1
                record.append(f'A\t{die.offset:x}\t{count}')
        self.types.extend(record)

    def walk_scope(self, die, files, base, out, depth):
        for child in die.iter_children():
            tag = child.tag
            if tag == 'DW_TAG_formal_parameter' or tag == 'DW_TAG_variable':
                where, ranges = self.location(child, base)
                kind = 'P' if tag == 'DW_TAG_formal_parameter' else 'V'
                out.append(f'{kind}\t{self.type_id(child)}\t{where}\t{self.decl(child, files)}\t{self.name(child)}')
                out.extend(f'\tR\t{low:x}\t{high:x}\t{expr}' for low, high, expr in ranges)
            elif tag == 'DW_TAG_lexical_block' and depth < 32:
                span = self.pc_range(child)
                out.append(f'B\t{span[0]:x}\t{span[1]:x}' if span else 'B\t-\t-')
                self.walk_scope(child, files, base, out, depth + 1)
                out.append('BE')
            elif tag == 'DW_TAG_inlined_subroutine' and depth < 32:
                span = self.pc_range(child)
                call_file = child.attributes.get('DW_AT_call_file')
                call_line = child.attributes.get('DW_AT_call_line')
                where = f'{files.get(call_file.value, 0) if call_file else 0}:{call_line.value if call_line else 0}'
                out.append(f'IN\t{span[0]:x}\t{span[1]:x}\t{where}\t{self.name(child)}' if span else f'IN\t-\t-\t{where}\t{self.name(child)}')
                self.walk_scope(child, files, base, out, depth + 1)
                out.append('BE')
            elif tag in TYPE_TAGS:
                self.walk_type(child)

    def walk_cu(self, cu):
        files, program = self.cu_files(cu)
        top = cu.get_top_DIE()
        base = top.attributes['DW_AT_low_pc'].value if 'DW_AT_low_pc' in top.attributes else 0
        for die in top.iter_children():
            tag = die.tag
            if tag in TYPE_TAGS:
                self.walk_type(die)
            elif tag == 'DW_TAG_subprogram':
                span = self.pc_range(die)
                if not span:
                    continue  # declaration or fully inlined
                body = [f'FN\t{span[0]:x}\t{span[1]:x}\t{self.decl(die, files)}\t{self.type_id(die)}\t{self.name(die)}']
                self.walk_scope(die, files, base, body, 0)
                self.functions.append((span[0], body))
            elif tag == 'DW_TAG_variable':
                where, _ = self.location(die, base)
                address = where[5:] if where.startswith('addr ') else '-'
                size = '-'
                external = 'DW_AT_external' in die.attributes
                self.globals.append(f'G\t{address}\t{size}\t{self.type_id(die)}\t{self.decl(die, files)}\t{self.name(die)}' + ('' if external else '\tstatic'))
        if program:
            for entry in program.get_entries():
                state = entry.state
                if state is None or state.end_sequence:
                    continue
                self.lines.append((state.address, files.get(state.file, 0), state.line, state.column))

    def symbols(self):
        out = []
        table = self.elf.get_section_by_name('.symtab')
        if not table:
            return out
        for symbol in table.iter_symbols():
            kind = symbol['st_info']['type'].replace('STT_', '')
            if not symbol.name or kind in ('SECTION', 'FILE'):
                continue
            bind = symbol['st_info']['bind'].replace('STB_', '')
            out.append((symbol['st_value'], f"S\t{symbol['st_value']:x}\t{symbol['st_size']:x}\t{kind}\t{bind}\t{text(symbol.name)}"))
        out.sort()
        return [line for _, line in out]

    def relocatable(self):
        loads = [s['p_vaddr'] for s in self.elf.iter_segments() if s['p_type'] == 'PT_LOAD']
        return 1 if self.elf['e_type'] == 'ET_DYN' or (loads and min(loads) == 0) else 0

    def render(self):
        if self.dwarf:
            for cu in self.dwarf.iter_CUs():
                self.walk_cu(cu)
        symbols = self.symbols()
        out = ['SDSYM 1', f'image\t{self.image}', f'arch\t{self.arch}', f'relocatable\t{self.relocatable()}',
               f'# {len(self.files)} files, {len(symbols)} symbols, {len(self.functions)} functions, '
               f'{len(self.globals)} globals, {len(self.lines)} line rows' + ('' if self.dwarf else ' (no DWARF: build with SYMBOLS=...:ON)')]
        out.append('[files]')
        out += [f'F\t{i}\t{path}' for i, path in enumerate(self.files, 1)]
        out.append('[types]')
        seen, types, skip = set(), [], False
        for line in self.types:
            if line.startswith('T\t'):
                key = line.split('\t', 2)[1]
                skip = key in seen
                seen.add(key)
            if not skip:
                types.append(line)
        out += types
        out.append('[symbols]')
        out += symbols
        out.append('[functions]')
        for _, body in sorted(self.functions, key=lambda item: item[0]):
            out += body
        out.append('[globals]')
        out += self.globals
        out.append('[lines]')
        previous = None
        for address, file_id, line, column in sorted(set(self.lines)):
            row = (address, file_id, line, column)
            if row != previous:
                out.append(f'L\t{address:x}\t{file_id}\t{line}\t{column}')
            previous = row
        return '\n'.join(out) + '\n'


def main():
    if len(sys.argv) != 5:
        sys.exit('usage: sdsym.py ELF OUTPUT IMAGE_PATH ARCH')
    elf_path, output, image, arch = sys.argv[1:]
    with open(elf_path, 'rb') as stream:
        rendered = Writer(ELFFile(stream), arch, image).render()
    temporary = output + '.tmp'
    with open(temporary, 'w', encoding='utf-8', newline='\n') as stream:
        stream.write(rendered)
    os.replace(temporary, output)


if __name__ == '__main__':
    main()
