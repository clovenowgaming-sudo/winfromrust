//! WinFromRust JS - a small JavaScript-subset interpreter in Rust.
//!
//! Supported: var/let/const, assignment, numbers (i64), strings,
//! booleans, + - * / %, comparisons, && || !, if/else, while, for,
//! blocks, and the builtins print() / console.log() / alert(),
//! abs(), min(), max(), len(). It executes as it parses: branches
//! and loops work by re-parsing source ranges with `exec` toggled.
//! A step limit stops runaway programs.

use core::ptr::addr_of_mut;

use crate::vga;
use crate::window::Window;

const MAX_STEPS: u32 = 200000;
const MAX_LOOP: u32 = 10000;

#[derive(Clone, Copy)]
enum Value {
    Num(i64),
    Str([u8; 48], u8),
    Bool(bool),
}

const ZERO: Value = Value::Num(0);

fn str_value(s: &[u8]) -> Value {
    let mut buf = [0u8; 48];
    let mut n = s.len();
    if n > buf.len() {
        n = buf.len();
    }
    let mut i = 0usize;
    while i < n {
        buf[i] = s[i];
        i += 1;
    }
    Value::Str(buf, n as u8)
}

fn truthy(v: Value) -> bool {
    match v {
        Value::Num(n) => n != 0,
        Value::Str(_, n) => n > 0,
        Value::Bool(b) => b,
    }
}

fn to_num(v: Value) -> i64 {
    match v {
        Value::Num(n) => n,
        Value::Bool(b) => {
            if b {
                1
            } else {
                0
            }
        }
        Value::Str(buf, len) => {
            // Parse a leading signed integer ("12x" -> 12, "x" -> 0).
            let mut i = 0usize;
            let mut neg = false;
            let mut value: i64 = 0;
            let mut any = false;
            if i < len as usize && buf[i] == b'-' {
                neg = true;
                i += 1;
            }
            while i < len as usize && buf[i] >= b'0' && buf[i] <= b'9' {
                value = value.wrapping_mul(10).wrapping_add((buf[i] - b'0') as i64);
                any = true;
                i += 1;
            }
            if !any {
                0
            } else if neg {
                -value
            } else {
                value
            }
        }
    }
}

fn value_to_bytes(v: Value, buf: &mut [u8]) -> usize {
    match v {
        Value::Str(data, len) => {
            let mut n = len as usize;
            if n > buf.len() {
                n = buf.len();
            }
            let mut i = 0usize;
            while i < n {
                buf[i] = data[i];
                i += 1;
            }
            n
        }
        Value::Bool(true) => {
            let s = b"true";
            let mut i = 0usize;
            while i < s.len() && i < buf.len() {
                buf[i] = s[i];
                i += 1;
            }
            i
        }
        Value::Bool(false) => {
            let s = b"false";
            let mut i = 0usize;
            while i < s.len() && i < buf.len() {
                buf[i] = s[i];
                i += 1;
            }
            i
        }
        Value::Num(n) => {
            let mut digits = [0u8; 20];
            let mut nd = 0usize;
            let mut pos = 0usize;
            let mag: u64 = if n < 0 {
                (-(n + 1)) as u64 + 1
            } else {
                n as u64
            };
            if n < 0 && pos < buf.len() {
                buf[pos] = b'-';
                pos += 1;
            }
            if mag == 0 {
                digits[nd] = b'0';
                nd += 1;
            }
            let mut m = mag;
            while m > 0 && nd < digits.len() {
                digits[nd] = b'0' + (m % 10) as u8;
                m /= 10;
                nd += 1;
            }
            while nd > 0 && pos < buf.len() {
                nd -= 1;
                buf[pos] = digits[nd];
                pos += 1;
            }
            pos
        }
    }
}

fn eq_bytes(a: &[u8], b: &[u8]) -> bool {
    if a.len() != b.len() {
        return false;
    }
    let mut i = 0usize;
    while i < a.len() {
        if a[i] != b[i] {
            return false;
        }
        i += 1;
    }
    true
}

struct Parser<'a> {
    src: &'a [u8],
    out: &'a mut [u8],
    out_len: usize,
    pos: usize,
    exec: bool,
    error: bool,
    steps: u32,
    var_names: [[u8; 16]; 32],
    var_lens: [u8; 32],
    var_vals: [Value; 32],
    var_count: usize,
}

impl<'a> Parser<'a> {
    fn new(src: &'a [u8], out: &'a mut [u8]) -> Parser<'a> {
        Parser {
            src,
            out,
            out_len: 0,
            pos: 0,
            exec: true,
            error: false,
            steps: 0,
            var_names: [[0; 16]; 32],
            var_lens: [0; 32],
            var_vals: [ZERO; 32],
            var_count: 0,
        }
    }

    fn peek(&self) -> u8 {
        if self.pos < self.src.len() {
            self.src[self.pos]
        } else {
            0
        }
    }

    fn peek_at(&self, off: usize) -> u8 {
        if self.pos + off < self.src.len() {
            self.src[self.pos + off]
        } else {
            0
        }
    }

    fn starts_at(&self, bytes: &[u8]) -> bool {
        if self.pos + bytes.len() > self.src.len() {
            return false;
        }
        eq_bytes(&self.src[self.pos..self.pos + bytes.len()], bytes)
    }

    fn skip_ws(&mut self) {
        loop {
            let start = self.pos;
            while self.pos < self.src.len() {
                let b = self.src[self.pos];
                if b == b' ' || b == b'\t' || b == b'\n' || b == b'\r' {
                    self.pos += 1;
                } else {
                    break;
                }
            }
            if self.starts_at(b"//") {
                while self.pos < self.src.len() && self.src[self.pos] != b'\n' {
                    self.pos += 1;
                }
                continue;
            }
            if self.starts_at(b"/*") {
                self.pos += 2;
                while self.pos + 1 < self.src.len()
                    && !(self.src[self.pos] == b'*' && self.src[self.pos + 1] == b'/')
                {
                    self.pos += 1;
                }
                if self.pos + 1 < self.src.len() {
                    self.pos += 2;
                }
                continue;
            }
            if self.pos == start {
                break;
            }
        }
    }

    fn step(&mut self) {
        self.steps += 1;
        if self.steps > MAX_STEPS && !self.error {
            self.fail(b"step limit exceeded (infinite loop?)");
            self.pos = self.src.len();
        }
    }

    fn fail(&mut self, msg: &[u8]) {
        if self.error {
            return;
        }
        self.error = true;
        if self.exec {
            self.append_out_str(b"Error: ");
            self.append_out_str(msg);
            self.append_out_str(b"\n");
        }
    }

    fn append_out_byte(&mut self, b: u8) {
        if self.out_len < self.out.len() {
            self.out[self.out_len] = b;
            self.out_len += 1;
        }
    }

    fn append_out_str(&mut self, s: &[u8]) {
        let mut i = 0usize;
        while i < s.len() {
            self.append_out_byte(s[i]);
            i += 1;
        }
    }

    fn append_value(&mut self, v: Value) {
        let mut buf = [0u8; 64];
        let n = value_to_bytes(v, &mut buf);
        let mut i = 0usize;
        while i < n {
            self.append_out_byte(buf[i]);
            i += 1;
        }
    }

    fn eat(&mut self, b: u8) -> bool {
        self.skip_ws();
        if self.peek() == b {
            self.pos += 1;
            true
        } else {
            false
        }
    }

    fn expect(&mut self, b: u8) -> bool {
        if self.eat(b) {
            true
        } else {
            self.fail(b"unexpected token");
            false
        }
    }

    fn is_name_start(b: u8) -> bool {
        (b >= b'a' && b <= b'z')
            || (b >= b'A' && b <= b'Z')
            || b == b'_'
            || b == b'$'
    }

    fn is_name_char(b: u8) -> bool {
        Self::is_name_start(b) || (b >= b'0' && b <= b'9') || b == b'.'
    }

    /// Parse an identifier (dots allowed for console.log). Returns length.
    fn parse_name(&mut self, buf: &mut [u8]) -> usize {
        self.skip_ws();
        if !Self::is_name_start(self.peek()) {
            return 0;
        }
        let mut n = 0usize;
        while self.pos < self.src.len() && Self::is_name_char(self.src[self.pos]) {
            if n < buf.len() {
                buf[n] = self.src[self.pos];
                n += 1;
            }
            self.pos += 1;
        }
        n
    }

    fn eat_keyword(&mut self, kw: &[u8]) -> bool {
        let save = self.pos;
        let mut name = [0u8; 16];
        let n = self.parse_name(&mut name);
        if n == kw.len() && eq_bytes(&name[..n], kw) {
            true
        } else {
            self.pos = save;
            false
        }
    }

    fn get_var(&self, name: &[u8]) -> Option<Value> {
        let mut i = 0usize;
        while i < self.var_count {
            let stored = &self.var_names[i][..self.var_lens[i] as usize];
            if eq_bytes(stored, name) {
                return Some(self.var_vals[i]);
            }
            i += 1;
        }
        None
    }

    fn set_var(&mut self, name: &[u8], value: Value) {
        let mut key = [0u8; 16];
        let mut klen = name.len();
        if klen > key.len() {
            klen = key.len();
        }
        let mut i = 0usize;
        while i < klen {
            key[i] = name[i];
            i += 1;
        }
        let mut j = 0usize;
        while j < self.var_count {
            let stored = &self.var_names[j][..self.var_lens[j] as usize];
            if eq_bytes(stored, &key[..klen]) {
                self.var_vals[j] = value;
                return;
            }
            j += 1;
        }
        if self.var_count < 32 {
            let idx = self.var_count;
            let mut t = 0usize;
            while t < klen {
                self.var_names[idx][t] = key[t];
                t += 1;
            }
            self.var_lens[idx] = klen as u8;
            self.var_vals[idx] = value;
            self.var_count += 1;
        }
    }

    // -- expressions ----------------------------------------------------------

    fn parse_expr(&mut self) -> Value {
        self.skip_ws();
        let save = self.pos;
        let mut name = [0u8; 32];
        let nlen = self.parse_name(&mut name);
        if nlen > 0 {
            self.skip_ws();
            if self.peek() == b'=' && self.peek_at(1) != b'=' {
                self.pos += 1;
                let v = self.parse_binary(1);
                if self.exec {
                    self.set_var(&name[..nlen], v);
                }
                return v;
            }
        }
        self.pos = save;
        self.parse_binary(1)
    }

    /// Operator codes: 1 ||, 2 &&, 3 ==, 4 !=, 5 <, 6 >, 7 <=, 8 >=,
    /// 9 +, 10 -, 11 *, 12 /, 13 %.
    fn peek_operator(&mut self) -> (u8, u8, usize) {
        self.skip_ws();
        let two = [self.peek(), self.peek_at(1)];
        if two == *b"||" {
            return (1, 1, 2);
        }
        if two == *b"&&" {
            return (2, 2, 2);
        }
        if two == *b"==" {
            return (3, 3, 2);
        }
        if two == *b"!=" {
            return (4, 3, 2);
        }
        if two == *b"<=" {
            return (7, 4, 2);
        }
        if two == *b">=" {
            return (8, 4, 2);
        }
        match self.peek() {
            b'<' => (5, 4, 1),
            b'>' => (6, 4, 1),
            b'+' => (9, 5, 1),
            b'-' => (10, 5, 1),
            b'*' => (11, 6, 1),
            b'/' => (12, 6, 1),
            b'%' => (13, 6, 1),
            _ => (0, 0, 0),
        }
    }

    fn parse_binary(&mut self, min_prec: u8) -> Value {
        let mut lhs = self.parse_unary();
        loop {
            let (op, prec, len) = self.peek_operator();
            if op == 0 || prec < min_prec {
                break;
            }
            self.pos += len;
            let rhs = self.parse_binary(prec + 1);
            lhs = self.apply_op(op, lhs, rhs);
            if self.error {
                break;
            }
        }
        lhs
    }

    fn parse_unary(&mut self) -> Value {
        self.skip_ws();
        self.step();
        if self.peek() == b'-' {
            self.pos += 1;
            let v = self.parse_unary();
            return Value::Num(to_num(v).wrapping_neg());
        }
        if self.peek() == b'!' && self.peek_at(1) != b'=' {
            self.pos += 1;
            let v = self.parse_unary();
            return Value::Bool(!truthy(v));
        }
        self.parse_primary()
    }

    fn parse_primary(&mut self) -> Value {
        self.skip_ws();
        let c = self.peek();
        if (c >= b'0' && c <= b'9') {
            return self.parse_number();
        }
        if c == b'"' || c == b'\'' {
            return self.parse_string();
        }
        if c == b'(' {
            self.pos += 1;
            let v = self.parse_expr();
            self.expect(b')');
            return v;
        }
        if Self::is_name_start(c) {
            let mut name = [0u8; 32];
            let nlen = self.parse_name(&mut name);
            let name = &name[..nlen];
            if eq_bytes(name, b"true") {
                return Value::Bool(true);
            }
            if eq_bytes(name, b"false") {
                return Value::Bool(false);
            }
            self.skip_ws();
            if self.peek() == b'(' {
                self.pos += 1;
                let mut args = [ZERO; 8];
                let mut argc = 0usize;
                self.skip_ws();
                if self.peek() != b')' {
                    loop {
                        let arg = self.parse_expr();
                        if argc < args.len() {
                            args[argc] = arg;
                            argc += 1;
                        }
                        if self.eat(b',') {
                            continue;
                        }
                        break;
                    }
                }
                self.expect(b')');
                return self.call_builtin(name, &args, argc);
            }
            return match self.get_var(name) {
                Some(v) => v,
                None => {
                    if self.exec {
                        self.fail(b"undefined variable");
                    }
                    ZERO
                }
            };
        }
        if c != 0 {
            self.fail(b"expected a value");
            self.pos += 1;
        }
        ZERO
    }

    fn call_builtin(&mut self, name: &[u8], args: &[Value; 8], argc: usize) -> Value {
        if eq_bytes(name, b"print") || eq_bytes(name, b"console.log")
            || eq_bytes(name, b"alert")
        {
            if self.exec {
                if argc > 0 {
                    self.append_value(args[0]);
                }
                self.append_out_byte(b'\n');
            }
            return ZERO;
        }
        if eq_bytes(name, b"abs") && argc > 0 {
            return Value::Num(to_num(args[0]).wrapping_abs());
        }
        if eq_bytes(name, b"min") && argc > 1 {
            let a = to_num(args[0]);
            let b = to_num(args[1]);
            return Value::Num(if a < b { a } else { b });
        }
        if eq_bytes(name, b"max") && argc > 1 {
            let a = to_num(args[0]);
            let b = to_num(args[1]);
            return Value::Num(if a > b { a } else { b });
        }
        if eq_bytes(name, b"len") && argc > 0 {
            return match args[0] {
                Value::Str(_, n) => Value::Num(n as i64),
                v => {
                    let mut buf = [0u8; 64];
                    Value::Num(value_to_bytes(v, &mut buf) as i64)
                }
            };
        }
        if self.exec {
            self.fail(b"unknown function");
        }
        ZERO
    }

    fn parse_number(&mut self) -> Value {
        let mut value: i64 = 0;
        while self.peek() >= b'0' && self.peek() <= b'9' {
            value = value.wrapping_mul(10).wrapping_add((self.peek() - b'0') as i64);
            self.pos += 1;
        }
        // Fractional part and exponent are consumed but truncated.
        if self.peek() == b'.' && self.peek_at(1) >= b'0' && self.peek_at(1) <= b'9' {
            self.pos += 1;
            while self.peek() >= b'0' && self.peek() <= b'9' {
                self.pos += 1;
            }
        }
        if self.peek() == b'e' || self.peek() == b'E' {
            self.pos += 1;
            if self.peek() == b'+' || self.peek() == b'-' {
                self.pos += 1;
            }
            while self.peek() >= b'0' && self.peek() <= b'9' {
                self.pos += 1;
            }
        }
        Value::Num(value)
    }

    fn parse_string(&mut self) -> Value {
        let quote = self.peek();
        self.pos += 1;
        let mut buf = [0u8; 48];
        let mut len = 0usize;
        while self.pos < self.src.len() && self.peek() != quote && self.peek() != b'\n' {
            let mut b = self.src[self.pos];
            self.pos += 1;
            if b == b'\\' && self.pos < self.src.len() {
                let e = self.src[self.pos];
                self.pos += 1;
                b = match e {
                    b'n' => b'\n',
                    b't' => b'\t',
                    b'r' => b'\r',
                    b'0' => 0,
                    other => other,
                };
            }
            if len < buf.len() {
                buf[len] = b;
                len += 1;
            }
        }
        if self.peek() == quote {
            self.pos += 1;
        }
        Value::Str(buf, len as u8)
    }

    fn str_bytes(v: Value) -> ([u8; 64], usize) {
        let mut buf = [0u8; 64];
        let n = value_to_bytes(v, &mut buf);
        (buf, n)
    }

    fn values_equal(&self, a: Value, b: Value) -> bool {
        match (a, b) {
            (Value::Str(x, xn), Value::Str(y, yn)) => {
                eq_bytes(&x[..xn as usize], &y[..yn as usize])
            }
            _ => to_num(a) == to_num(b) && truthy(a) == truthy(b),
        }
    }

    fn apply_op(&mut self, op: u8, lhs: Value, rhs: Value) -> Value {
        match op {
            1 => Value::Bool(truthy(lhs) || truthy(rhs)),
            2 => Value::Bool(truthy(lhs) && truthy(rhs)),
            3 => Value::Bool(self.values_equal(lhs, rhs)),
            4 => Value::Bool(!self.values_equal(lhs, rhs)),
            5 | 6 | 7 | 8 => {
                let ord = compare_values(lhs, rhs);
                Value::Bool(match op {
                    5 => ord < 0,
                    6 => ord > 0,
                    7 => ord <= 0,
                    _ => ord >= 0,
                })
            }
            9 => {
                let lhs_str = matches!(lhs, Value::Str(..));
                let rhs_str = matches!(rhs, Value::Str(..));
                if lhs_str || rhs_str {
                    let (a, an) = Self::str_bytes(lhs);
                    let (b, bn) = Self::str_bytes(rhs);
                    let mut buf = [0u8; 48];
                    let mut n = 0usize;
                    let mut i = 0usize;
                    while i < an && n < buf.len() {
                        buf[n] = a[i];
                        n += 1;
                        i += 1;
                    }
                    i = 0;
                    while i < bn && n < buf.len() {
                        buf[n] = b[i];
                        n += 1;
                        i += 1;
                    }
                    Value::Str(buf, n as u8)
                } else {
                    Value::Num(to_num(lhs).wrapping_add(to_num(rhs)))
                }
            }
            10 => Value::Num(to_num(lhs).wrapping_sub(to_num(rhs))),
            11 => Value::Num(to_num(lhs).wrapping_mul(to_num(rhs))),
            12 => {
                let d = to_num(rhs);
                if d == 0 {
                    self.fail(b"division by zero");
                    ZERO
                } else {
                    Value::Num(to_num(lhs).wrapping_div(d))
                }
            }
            13 => {
                let d = to_num(rhs);
                if d == 0 {
                    self.fail(b"division by zero");
                    ZERO
                } else {
                    Value::Num(to_num(lhs).wrapping_rem(d))
                }
            }
            _ => ZERO,
        }
    }

    // -- statements ------------------------------------------------------------

    fn parse_var_decl(&mut self) {
        let mut name = [0u8; 32];
        let nlen = self.parse_name(&mut name);
        self.skip_ws();
        let mut value = ZERO;
        if self.peek() == b'=' && self.peek_at(1) != b'=' {
            self.pos += 1;
            value = self.parse_expr();
        }
        if self.exec && nlen > 0 {
            self.set_var(&name[..nlen], value);
        }
        self.eat(b';');
    }

    fn parse_program(&mut self) {
        while self.pos < self.src.len() {
            self.skip_ws();
            if self.peek() == 0 {
                break;
            }
            let before = self.pos;
            self.parse_stmt();
            if self.error {
                break;
            }
            if self.pos == before {
                self.pos += 1;
            }
        }
    }

    fn parse_block(&mut self) {
        // Assumes '{' already consumed.
        while self.pos < self.src.len() {
            self.skip_ws();
            if self.peek() == b'}' {
                break;
            }
            let before = self.pos;
            self.parse_stmt();
            if self.error {
                return;
            }
            if self.pos == before {
                self.pos += 1;
            }
        }
        self.expect(b'}');
    }

    fn parse_stmt(&mut self) {
        self.skip_ws();
        let c = self.peek();
        if c == 0 || c == b'}' {
            return;
        }
        if c == b'{' {
            self.pos += 1;
            self.parse_block();
            return;
        }
        if c == b';' {
            self.pos += 1;
            return;
        }

        if self.eat_keyword(b"if") {
            if !self.eat(b'(') {
                self.fail(b"if: expected (");
                return;
            }
            let parent = self.exec;
            let cond = self.parse_expr();
            self.expect(b')');
            self.exec = parent && truthy(cond);
            self.parse_stmt();
            if self.eat_keyword(b"else") {
                self.exec = parent && !truthy(cond);
                self.parse_stmt();
            }
            self.exec = parent;
            return;
        }

        if self.eat_keyword(b"while") {
            if !self.eat(b'(') {
                self.fail(b"while: expected (");
                return;
            }
            let parent = self.exec;
            let cond_start = self.pos;
            let mut guard: u32 = 0;
            loop {
                self.pos = cond_start;
                let cond = self.parse_expr();
                if !self.eat(b')') {
                    break;
                }
                if !parent || !truthy(cond) {
                    self.exec = false;
                    self.parse_stmt();
                    self.exec = parent;
                    break;
                }
                guard += 1;
                self.step();
                if guard > MAX_LOOP || self.error {
                    self.fail(b"loop limit exceeded");
                    self.exec = false;
                    self.parse_stmt();
                    self.exec = parent;
                    break;
                }
                self.parse_stmt();
                if self.error {
                    break;
                }
            }
            self.exec = parent;
            return;
        }

        if self.eat_keyword(b"for") {
            self.parse_for();
            return;
        }

        if self.eat_keyword(b"var") || self.eat_keyword(b"let")
            || self.eat_keyword(b"const")
        {
            self.parse_var_decl();
            return;
        }

        if self.eat_keyword(b"return") {
            self.skip_ws();
            if self.peek() != b';' && self.peek() != b'}' && self.peek() != 0 {
                let _ = self.parse_expr();
            }
            self.eat(b';');
            self.pos = self.src.len();
            return;
        }

        let _ = self.parse_expr();
        self.eat(b';');
    }

    fn parse_for(&mut self) {
        if !self.eat(b'(') {
            self.fail(b"for: expected (");
            return;
        }
        let parent = self.exec;
        // init
        self.skip_ws();
        if self.peek() == b';' {
            // empty init
        } else if self.eat_keyword(b"var") || self.eat_keyword(b"let")
            || self.eat_keyword(b"const")
        {
            self.parse_var_decl();
            // parse_var_decl ate the ';' delimiter already; continue below
            // by treating the rest specially.
            self.parse_for_rest(parent);
            return;
        } else {
            let _ = self.parse_expr();
        }
        self.expect(b';');
        self.parse_for_rest(parent);
    }

    fn parse_for_rest(&mut self, parent: bool) {
        let cond_start = self.pos;
        let has_cond = self.peek() != b';';
        if has_cond {
            let _ = self.parse_expr();
        }
        if !self.expect(b';') {
            return;
        }
        let step_start = self.pos;
        let has_step = self.peek() != b')';
        if has_step {
            let _ = self.parse_expr();
        }
        if !self.expect(b')') {
            return;
        }
        let body_start = self.pos;
        let mut guard: u32 = 0;
        loop {
            let mut cond = true;
            if has_cond {
                self.pos = cond_start;
                cond = truthy(self.parse_expr());
            }
            self.pos = body_start;
            if !parent || !cond {
                self.exec = false;
                self.parse_stmt();
                self.exec = parent;
                break;
            }
            guard += 1;
            self.step();
            if guard > MAX_LOOP || self.error {
                self.fail(b"loop limit exceeded");
                self.exec = false;
                self.parse_stmt();
                self.exec = parent;
                break;
            }
            self.parse_stmt();
            if self.error {
                break;
            }
            if has_step {
                self.pos = step_start;
                let _ = self.parse_expr();
            }
        }
        self.exec = parent;
    }
}

fn compare_values(a: Value, b: Value) -> i32 {
    let a_str = matches!(a, Value::Str(..));
    let b_str = matches!(b, Value::Str(..));
    if a_str && b_str {
        let (x, xn) = Parser::str_bytes(a);
        let (y, yn) = Parser::str_bytes(b);
        let mut i = 0usize;
        while i < xn && i < yn {
            if x[i] != y[i] {
                return x[i] as i32 - y[i] as i32;
            }
            i += 1;
        }
        return xn as i32 - yn as i32;
    }
    let an = to_num(a);
    let bn = to_num(b);
    if an < bn {
        -1
    } else if an > bn {
        1
    } else {
        0
    }
}

// -- Window integration ---------------------------------------------------------

static mut RUN_SRC: [u8; 4096] = [0; 4096];
static mut RUN_OUT: [u8; 2048] = [0; 2048];

/// Run the window's program text and store output in its `out` buffer.
pub fn run_window(win: &mut Window) {
    let src = unsafe { &mut *addr_of_mut!(RUN_SRC) };
    let mut n = win.text_len;
    if n > src.len() {
        n = src.len();
    }
    let mut i = 0usize;
    while i < n {
        src[i] = win.text[i];
        i += 1;
    }
    let out = unsafe { &mut *addr_of_mut!(RUN_OUT) };
    let src_ref: &[u8] = &src[..n];
    let mut parser = Parser::new(src_ref, out);
    parser.parse_program();
    let out_len = parser.out_len;
    win.clear_out();
    let mut j = 0usize;
    while j < out_len {
        let b = parser.out[j];
        win.append_out_byte(b);
        j += 1;
    }
    if win.out_len == 0 {
        win.append_out_str(b"(no output - use print(...) to show text)\n");
    }
}

pub fn draw_js(win: &Window) {
    let inner_x = win.x + 1;
    let max_x = win.x + win.w - 1;
    let border_bottom = win.y + win.h - 1;
    let out_rows = 6usize;
    let sep_y = border_bottom.saturating_sub(out_rows + 1);
    if sep_y <= win.y + 2 {
        win.draw_buffer(&win.text[..win.text_len], inner_x, win.y + 2, max_x,
                        border_bottom, 0);
        return;
    }
    win.draw_buffer(&win.text[..win.text_len], inner_x, win.y + 2, max_x, sep_y, 0);
    let mut cx = inner_x;
    while cx < max_x {
        vga::put_char(cx, sep_y, b'-', vga::ATTR_WINDOW_BODY);
        cx += 1;
    }
    let visible = border_bottom.saturating_sub(sep_y + 1);
    let width = max_x.saturating_sub(inner_x);
    let total = Window::count_wrapped_lines(&win.out[..win.out_len], width);
    let skip = total.saturating_sub(visible);
    win.draw_buffer(&win.out[..win.out_len], inner_x, sep_y + 1, max_x,
                    border_bottom, skip);
}
