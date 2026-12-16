// Copyright (c) 2026 ttldtor.
// SPDX-License-Identifier: BSL-1.0
// Distinct language examples for a fresh complete lexical pass.
// Format examples and aliases do not contribute to this language count.
// Occurrence indexes are zero-based exact substrings, including comment text.
// No folding, incremental restart, or complete grammar guarantee is implied.

constexpr Oracle EXPECTED_0[]{
  {"module", "syntax.keyword"},
  {"/+ outer /+ inner +/ tail +/", "syntax.comment"},
  {"\"hello\"", "syntax.string"},
  {"1.5e+10", "syntax.number"},
};

constexpr Oracle EXPECTED_1[]{
  {"(* nested (* comment *) block *)", "syntax.comment"},
  {"let", "syntax.keyword"},
  {"\"\"\"line one\nline two\"\"\"", "syntax.string"},
  {"$\"count={1 + 2}\"", "syntax.string"},
};

constexpr Oracle EXPECTED_2[]{
  {"#include <string>", "syntax.preprocessor"},
  {"// raw string keeps escapes literal", "syntax.comment"},
  {"R\"tag(C:\\temp\\file)tag\"", "syntax.string"},
  {"return", "syntax.keyword"},
};

constexpr Oracle EXPECTED_3[]{
  {"def", "syntax.keyword"},
  {"f\"hello {", "syntax.string"},
  {"}\"", "syntax.string"},
  {"13", "syntax.number"},
  {"+", "syntax.operator"},
  {"42", "syntax.number"},
  {"# simple comment", "syntax.comment"},
};

constexpr Oracle EXPECTED_4[]{
  {"fn", "syntax.keyword"},
  {"r#\"raw \"quote\" text\"#", "syntax.string"},
  {"7", "syntax.number"},
  {"// print values", "syntax.comment"},
};

constexpr Oracle EXPECTED_5[]{
  {"#include <stdio.h>", "syntax.preprocessor"},
  {"int", "syntax.keyword"},
  {"/* block comment */", "syntax.comment"},
};

constexpr Oracle EXPECTED_6[]{
  {"using", "syntax.keyword"},
  {"\"count=\"", "syntax.string"},
  {"public", "syntax.keyword"},
};

constexpr Oracle EXPECTED_7[]{
  {"public", "syntax.keyword"},
  {"42", "syntax.number"},
  {"\"value=\"", "syntax.string"},
};

constexpr Oracle EXPECTED_8[]{
  {"const", "syntax.keyword"},
  {"\"total=\"", "syntax.string"},
  {"2", "syntax.number"},
};

constexpr Oracle EXPECTED_9[]{
  {"interface", "syntax.keyword"},
  {"function", "syntax.keyword"},
  {"3", "syntax.number"},
};

constexpr Oracle EXPECTED_10[]{
  {"package", "syntax.keyword"},
  {"\"fmt\"", "syntax.string"},
  {"return", "syntax.keyword"},
};

constexpr Oracle EXPECTED_11[]{
  {"// simple sum", "syntax.comment"},
  {"fun", "syntax.keyword"},
  {"2", "syntax.number"},
};

constexpr Oracle EXPECTED_12[]{
  {"func", "syntax.keyword"},
  {"let", "syntax.keyword"},
  {"2", "syntax.number"},
};

constexpr Oracle EXPECTED_13[]{
  {"object", "syntax.keyword"},
  {"def", "syntax.keyword"},
  {"2", "syntax.number"},
};

constexpr Oracle EXPECTED_14[]{
  {"pragma", "syntax.keyword"},
  {"contract", "syntax.keyword"},
  {"1", "syntax.number"},
};

constexpr Oracle EXPECTED_15[]{
  {"#import <Foundation/Foundation.h>", "syntax.preprocessor"},
  {"// simple class", "syntax.comment"},
  {"@interface", "syntax.keyword"},
};

constexpr Oracle EXPECTED_16[]{
  {"# add two numbers", "syntax.comment"},
  {"def", "syntax.keyword"},
  {"\"sum=", "syntax.string"},
  {"#{", "syntax.operator"},
  {"2", "syntax.number"},
  {"3", "syntax.number"},
};

constexpr Oracle EXPECTED_17[]{
  {"// greet user", "syntax.comment"},
  {"\"world\"", "syntax.string"},
  {"echo", "syntax.keyword"},
};

constexpr Oracle EXPECTED_18[]{
  {"# greet user", "syntax.comment"},
  {"use", "syntax.keyword"},
  {"\"world\"", "syntax.string"},
};

constexpr Oracle EXPECTED_19[]{
  {"-- simple sum", "syntax.comment"},
  {"local", "syntax.keyword"},
  {"\"sum=\"", "syntax.string"},
  {"2", "syntax.number"},
};

constexpr Oracle EXPECTED_20[]{
  {"module", "syntax.keyword"},
  {"-- simple sum", "syntax.comment"},
  {"Int", "syntax.type"},
  {"2", "syntax.number"},
};

constexpr Oracle EXPECTED_21[]{
  {"let", "syntax.keyword"},
  {"(* nested (* comment *) block *)", "syntax.comment"},
  {"2", "syntax.number"},
};

constexpr Oracle EXPECTED_22[]{
  {"fun", "syntax.keyword"},
  {"(* nested (* comment *) block *)", "syntax.comment"},
  {"2", "syntax.number"},
};

constexpr Oracle EXPECTED_23[]{
  {"defn", "syntax.keyword"},
  {";; simple comment", "syntax.comment"},
  {"\"sum\"", "syntax.string"},
  {"2", "syntax.number"},
};

constexpr Oracle EXPECTED_24[]{
  {"define", "syntax.keyword"},
  {"; simple comment", "syntax.comment"},
  {"\"sum\"", "syntax.string"},
};

constexpr Oracle EXPECTED_25[]{
  {"defun", "syntax.keyword"},
  {";; simple comment", "syntax.comment"},
  {"\"sum\"", "syntax.string"},
  {"2", "syntax.number"},
};

constexpr Oracle EXPECTED_26[]{
  {"%% simple case", "syntax.comment"},
  {"case", "syntax.keyword", 1},
  {"\"positive\"", "syntax.string"},
  {"0", "syntax.number"},
};

constexpr Oracle EXPECTED_27[]{
  {"defmodule", "syntax.keyword"}, {"# simple function", "syntax.comment"},
  {"\"sum=", "syntax.string"},     {"#{", "syntax.operator"},
  {"2", "syntax.number"},          {"3", "syntax.number"},
};

constexpr Oracle EXPECTED_28[]{
  {"function", "syntax.keyword"},
  {"2", "syntax.number"},
  {"# comment", "syntax.comment"},
};

constexpr Oracle EXPECTED_29[]{
  {"# sum a vector", "syntax.comment"},
  {"function", "syntax.keyword"},
  {"1", "syntax.number"},
};

constexpr Oracle EXPECTED_30[]{
  {"% compute a sum", "syntax.comment"},
  {"function", "syntax.keyword"},
  {"2", "syntax.number"},
};

constexpr Oracle EXPECTED_31[]{
  {"% compute a sum", "syntax.comment"},
  {"function", "syntax.keyword"},
  {"2", "syntax.number"},
};

constexpr Oracle EXPECTED_32[]{
  {"/* compute a small expression */", "syntax.comment"},
  {"\"positive\"", "syntax.string"},
  {"2", "syntax.number"},
};

constexpr Oracle EXPECTED_33[]{
  {"-- compute totals", "syntax.comment"},
  {"SELECT", "syntax.keyword"},
  {"'paid'", "syntax.string"},
};

constexpr Oracle EXPECTED_34[]{
  {"# print a greeting", "syntax.comment"},
  {"echo", "syntax.keyword"},
  {"\"hello $name\"", "syntax.string"},
};

constexpr Oracle EXPECTED_35[]{
  {"# greet user", "syntax.comment"},
  {"\"hello $name total=$total\"", "syntax.string"},
  {"2", "syntax.number"},
};

constexpr Oracle EXPECTED_36[]{
  {"rem simple greeting", "syntax.comment"},
  {"set", "syntax.keyword"},
  {"echo", "syntax.keyword"},
};

constexpr Oracle EXPECTED_37[]{
  {"rem simple script", "syntax.comment"},
  {"set", "syntax.keyword"},
  {"2", "syntax.normal"},
};

constexpr Oracle EXPECTED_38[]{
  {"cmake_minimum_required", "syntax.keyword"},
  {"# build executable", "syntax.comment"},
  {"VERSION", "syntax.keyword"},
  {"42", "syntax.number"},
};

constexpr Oracle EXPECTED_39[]{
  {"# build helper", "syntax.comment"},
  {"include", "syntax.preprocessor"},
};

constexpr Oracle EXPECTED_40[]{
  {"FROM", "syntax.keyword"},
  {"# install a shell", "syntax.comment"},
  {"\"echo\"", "syntax.string"},
};

constexpr Oracle EXPECTED_41[]{
  {"const", "syntax.keyword"},
  {"\"std\"", "syntax.string"},
  {"// simple sum", "syntax.comment"},
};

constexpr Oracle EXPECTED_42[]{
  {"# add two values", "syntax.comment"},
  {"proc", "syntax.keyword"},
  {"2", "syntax.number"},
};

constexpr Oracle EXPECTED_43[]{
  {"# simple attribute set", "syntax.comment"},
  {"let", "syntax.keyword"},
  {"\"demo\"", "syntax.string"},
  {"2", "syntax.number"},
};

constexpr Oracle EXPECTED_44[]{
  {"! simple sum", "syntax.comment"},
  {"program", "syntax.keyword"},
  {"\"total\"", "syntax.string"},
  {"2", "syntax.number"},
};

constexpr Oracle EXPECTED_45[]{
  {"{ simple sum }", "syntax.comment"},
  {"program", "syntax.keyword"},
  {"'sum='", "syntax.string"},
  {"2", "syntax.number"},
};

constexpr Oracle EXPECTED_46[]{
  {"-- simple sum", "syntax.comment"},
  {"procedure", "syntax.keyword"},
  {"\"Hello Ada\"", "syntax.string"},
  {"2", "syntax.number"},
};

constexpr Oracle EXPECTED_47[]{
  {"IDENTIFICATION", "syntax.keyword"},
  {"\"HELLO\"", "syntax.string"},
  {"STOP", "syntax.keyword"},
};

constexpr Oracle EXPECTED_48[]{
  {"-- simple feature", "syntax.comment"},
  {"class", "syntax.keyword"},
  {"\"Hello Eiffel\"", "syntax.string"},
};

constexpr Oracle EXPECTED_49[]{
  {"(* simple module *)", "syntax.comment"},
  {"MODULE", "syntax.keyword"},
  {"2", "syntax.number"},
};

constexpr Oracle EXPECTED_50[]{
  {"\"simple sum\"", "syntax.comment"},
  {"'total='", "syntax.string"},
  {"2", "syntax.number"},
};

constexpr Oracle EXPECTED_51[]{
  {"IF", "syntax.keyword"},
  {"\\ print sign", "syntax.comment"},
  {"5", "syntax.number"},
};

constexpr Oracle EXPECTED_52[]{
  {"% simple text", "syntax.comment"},
  {"(hello)", "syntax.string"},
  {"12", "syntax.number"},
};

constexpr Oracle EXPECTED_53[]{
  {"% draw a path", "syntax.comment"},
  {"beginfig", "syntax.keyword"},
  {"0", "syntax.number"},
};

constexpr Oracle EXPECTED_54[]{
  {"// draw a circle", "syntax.comment"},
  {"\"circle\"", "syntax.string"},
  {"1", "syntax.number"},
};

constexpr Oracle EXPECTED_55[]{
  {"// simple sphere scene", "syntax.comment"},
  {"camera", "syntax.keyword"},
  {"1", "syntax.number"},
};

constexpr Oracle EXPECTED_56[]{
  {"; simple sine tone", "syntax.comment"},
  {"instr", "syntax.keyword"},
  {"44100", "syntax.number"},
};

constexpr Oracle EXPECTED_57[]{
  {"-- simple counter", "syntax.comment"},
  {"library", "syntax.keyword"},
  {"entity", "syntax.keyword"},
};

constexpr Oracle EXPECTED_58[]{
  {"// simple module", "syntax.comment"},
  {"module", "syntax.keyword", 1},
  {"1'b1", "syntax.number"},
};

constexpr Oracle EXPECTED_59[]{
  {"-- simple struct", "syntax.comment"},
  {"struct", "syntax.keyword", 1},
  {"8", "syntax.number"},
};

constexpr Oracle EXPECTED_60[]{
  {"FUNCTION_BLOCK", "syntax.keyword"},
  {"INT", "syntax.type"},
  {"2", "syntax.number"},
};

constexpr Oracle EXPECTED_61[]{
  {"extends", "syntax.keyword"},
  {"func", "syntax.keyword"},
  {"2", "syntax.number"},
};

constexpr Oracle EXPECTED_62[]{
  {"// simple sum", "syntax.comment"},
  {"int", "syntax.type"},
  {"'sum=$total'", "syntax.string"},
  {"2", "syntax.number"},
};

constexpr Oracle EXPECTED_63[]{
  {"// simple closure", "syntax.comment"},
  {"def", "syntax.keyword"},
  {"\"sum=${total}\"", "syntax.string"},
  {"2", "syntax.number"},
};

constexpr Oracle EXPECTED_64[]{
  {"# compute a sum", "syntax.comment"},
  {"\"sum=", "syntax.string"},
  {"#{", "syntax.operator"},
  {"13", "syntax.number"},
  {"2", "syntax.number"},
};

constexpr Oracle EXPECTED_65[]{
  {"# simple greeting", "syntax.comment"},
  {"my", "syntax.keyword"},
  {"\"world\"", "syntax.string"},
};

constexpr Oracle EXPECTED_66[]{
  {"; simple sum", "syntax.comment"},
  {"func", "syntax.keyword"},
  {"\"sum\"", "syntax.string"},
  {"2", "syntax.number"},
};

constexpr Oracle EXPECTED_67[]{
  {"# add two values", "syntax.comment"},
  {"proc", "syntax.keyword"},
  {"\"total=", "syntax.string"},
  {"[", "syntax.operator"},
  {"]", "syntax.operator"},
};

constexpr Oracle EXPECTED_68[]{
  {"' simple message", "syntax.comment"},
  {"Dim", "syntax.keyword"},
  {"\"world\"", "syntax.string"},
};

constexpr Oracle EXPECTED_69[]{
  {"' simple sum", "syntax.comment"},
  {"Module", "syntax.keyword"},
  {"\"sum=\"", "syntax.string"},
  {"2", "syntax.number"},
};

constexpr Oracle EXPECTED_70[]{
  {"% simple relation", "syntax.comment"},
  {"class", "syntax.keyword"},
  {"clauses", "syntax.keyword"},
};

constexpr Oracle EXPECTED_71[]{
  {"/* simple addition */", "syntax.comment"},
  {"PROCEDURE", "syntax.keyword"},
  {"RETURN", "syntax.keyword"},
};

constexpr Oracle EXPECTED_72[]{
  {"// simple sum", "syntax.comment"},
  {"PROCEDURE", "syntax.keyword"},
  {"\"sum=\"", "syntax.string"},
  {"2", "syntax.number"},
};

constexpr Oracle EXPECTED_73[]{
  {"// simple sum", "syntax.comment"},
  {"integer", "syntax.keyword"},
  {"\"sum=\"", "syntax.string"},
  {"2", "syntax.number"},
};

constexpr Oracle EXPECTED_74[]{
  {"// simple function", "syntax.comment"},
  {"function", "syntax.keyword", 1},
  {"return", "syntax.keyword"},
};

constexpr Oracle EXPECTED_75[]{
  {"_proc", "syntax.keyword"},
  {"_return", "syntax.keyword"},
  {"2", "syntax.number"},
};

constexpr Oracle EXPECTED_76[]{
  {"; simple add", "syntax.comment"},
  {"Function", "syntax.keyword"},
  {"2", "syntax.number"},
};

constexpr Oracle EXPECTED_77[]{
  {"# simple alias", "syntax.comment"},
  {"alias", "syntax.keyword", 1},
  {"\"sum\"", "syntax.string"},
  {"2", "syntax.number"},
};

constexpr Oracle EXPECTED_78[]{
  {"; simple setup", "syntax.comment"},
  {"\"hello.txt\"", "syntax.string"},
  {"1.0", "syntax.normal"},
  {"AppVersion", "syntax.keyword"},
};

constexpr Oracle EXPECTED_79[]{
  {"; simple installer", "syntax.comment"},
  {"Name", "syntax.function"},
  {"\"Demo\"", "syntax.string"},
};

constexpr Oracle EXPECTED_80[]{
  {"// simple window", "syntax.comment"},
  {"Window", "syntax.keyword"},
  {"\"Demo\"", "syntax.string"},
};

constexpr Oracle EXPECTED_81[]{
  {"! simple beam example", "syntax.comment"},
  {"/PREP7", "syntax.keyword"},
  {"210000", "syntax.number"},
};

constexpr Oracle EXPECTED_82[]{
  {"// simple filter", "syntax.comment"},
  {"IMPORT", "syntax.keyword"},
  {"1", "syntax.number"},
};

constexpr Oracle EXPECTED_83[]{
  {"# compute a factorial", "syntax.comment"},
  {"function", "syntax.keyword"},
  {"0", "syntax.number"},
};

constexpr Oracle EXPECTED_84[]{
  {"; simple loop", "syntax.comment"},
  {"For", "syntax.keyword"},
  {"\"Hello\"", "syntax.string"},
  {"640", "syntax.number"},
};

constexpr Oracle EXPECTED_85[]{
  {"' simple sum", "syntax.comment"},
  {"Dim", "syntax.keyword"},
  {"\"sum=\"", "syntax.string"},
  {"2", "syntax.number"},
};

constexpr Oracle EXPECTED_86[]{
  {"' simple sum", "syntax.comment"},
  {"#COMPILE EXE", "syntax.preprocessor"},
  {"FUNCTION", "syntax.keyword"},
  {"\"sum=\"", "syntax.string"},
};

constexpr Oracle EXPECTED_87[]{
  {"; simple message", "syntax.comment"},
  {"\"Demo\"", "syntax.string"},
  {"2", "syntax.number"},
};

constexpr Oracle EXPECTED_88[]{
  {"PROGRAM", "syntax.keyword"},
  {"PROCEDURE", "syntax.keyword"},
  {"RETURN", "syntax.keyword"},
};

constexpr Oracle EXPECTED_89[]{
  {"// simple object", "syntax.comment"},
  {"Object", "syntax.keyword"},
  {"\"Hello\"", "syntax.string"},
};

constexpr Oracle EXPECTED_90[]{
  {"| simple sum", "syntax.comment"},
  {"function", "syntax.keyword"},
  {"return", "syntax.keyword"},
};

constexpr Oracle EXPECTED_91[]{
  {"#include <tads.h>", "syntax.preprocessor"},
  {"local", "syntax.keyword"},
  {"\"Hello, world!\\n\"", "syntax.string"},
  {"2", "syntax.number"},
};

constexpr Oracle EXPECTED_92[]{
  {"PROC", "syntax.keyword"},
  {"INT", "syntax.keyword"},
  {"RETURN", "syntax.keyword"},
};

constexpr Oracle EXPECTED_93[]{
  {"== simple macro", "syntax.comment"},
  {"?TACL", "syntax.preprocessor"},
  {"2", "syntax.number"},
};

constexpr Oracle EXPECTED_94[]{
  {"* summarize values", "syntax.comment"},
  {"clear", "syntax.keyword"},
  {"\"done\"", "syntax.string"},
  {"2", "syntax.number"},
};

constexpr Oracle EXPECTED_95[]{
  {"/* simple sum */", "syntax.comment"},
  {"data", "syntax.keyword"},
  {"42", "syntax.number"},
};

constexpr Oracle EXPECTED_96[]{
  {"; simple sum", "syntax.comment"},
  {"Local", "syntax.keyword"},
  {"\"Demo\"", "syntax.string"},
  {"2", "syntax.number"},
};

constexpr Oracle EXPECTED_97[]{
  {"/* simple sum */", "syntax.comment"}, {"DEFINE", "syntax.keyword"}, {"DISPLAY", "syntax.keyword"},
  {"\"sum=\"", "syntax.string"},          {"2", "syntax.number"},
};

constexpr Oracle EXPECTED_98[]{
  {".method", "syntax.keyword"},
  {"int32", "syntax.keyword"},
  {"ret", "syntax.keyword"},
};

constexpr Oracle EXPECTED_99[]{
  {"; simple addition", "syntax.comment"},
  {"mov", "syntax.keyword"},
  {"2", "syntax.number"},
};

constexpr Example EXAMPLES[]{
  {"d", "D",
   "module demo;\n/+ outer /+ inner +/ tail +/\nint main() {\n    auto text = \"hello\";\n    auto value = 1.5e+10;\n  "
   "  return cast(int)value;\n}\n",
   EXPECTED_0},
  {"fsharp", "F#",
   "(* nested (* comment *) block *)\nlet triple = \"\"\"line one\nline two\"\"\"\nlet value = $\"count={1 + 2}\"\n",
   EXPECTED_1},
  {"cpp", "C++",
   "#include <string>\n// raw string keeps escapes literal\nconst char *path = R\"tag(C:\\temp\\file)tag\";\nint "
   "main() {\n    return 0;\n}\n",
   EXPECTED_2},
  {"python", "Python",
   "def greet(name: str) -> str:\n    return f\"hello {name + 13}\"\nvalue = 42\n# simple comment\n", EXPECTED_3},
  {"rust", "Rust",
   "fn main() {\n    let text = r#\"raw \"quote\" text\"#;\n    let count: i32 = 7;\n    println!(\"{} {}\", text, "
   "count); // print values\n}\n",
   EXPECTED_4},
  {"c", "C", "#include <stdio.h>\nint add(int a, int b) {\n    return a + b;\n}\n/* block comment */\n", EXPECTED_5},
  {"csharp", "C#",
   "using System;\npublic class Greeter {\n    public static string Say(int n) {\n        return \"count=\" + n;\n    "
   "}\n}\n",
   EXPECTED_6},
  {"java", "Java",
   "public class Main {\n    public static void main(String[] args) {\n        int x = 42;\n        "
   "System.out.println(\"value=\" + x);\n    }\n}\n",
   EXPECTED_7},
  {"javascript", "JavaScript",
   "const add = (a, b) => a + b;\nlet total = add(2, 3);\nconsole.log(\"total=\" + total);\n", EXPECTED_8},
  {"typescript", "TypeScript",
   "interface Point { x: number; y: number; }\nfunction length(p: Point): number {\n  return p.x + p.y;\n}\nconst p: "
   "Point = { x: 3, y: 4 };\n",
   EXPECTED_9},
  {"go", "Go", "package main\nimport \"fmt\"\nfunc add(a int, b int) int {\n    return a + b\n}\n", EXPECTED_10},
  {"kotlin", "Kotlin", "// simple sum\nfun add(a: Int, b: Int): Int {\n    return a + b\n}\nval total = add(2, 3)\n",
   EXPECTED_11},
  {"swift", "Swift", "func add(_ a: Int, _ b: Int) -> Int {\n    return a + b\n}\nlet total = add(2, 3)\n",
   EXPECTED_12},
  {"scala", "Scala", "object Main {\n  def add(a: Int, b: Int): Int = {\n    a + b\n  }\n  val total = add(2, 3)\n}\n",
   EXPECTED_13},
  {"solidity", "Solidity",
   "pragma solidity ^0.8.0;\ncontract Counter {\n    uint256 public value;\n    function bump() public { value = value "
   "+ 1; }\n}\n",
   EXPECTED_14},
  {"objective-c", "Objective-C",
   "#import <Foundation/Foundation.h>\n// simple class\n@interface Greeter : NSObject\n- (NSString *)message;\n@end\n",
   EXPECTED_15},
  {"ruby", "Ruby", "# add two numbers\ndef add(a, b)\n  a + b\nend\nputs \"sum=#{add(2, 3)}\"\n", EXPECTED_16},
  {"php", "PHP", "<?php\n// greet user\n$name = \"world\";\necho \"hello \" . $name;\n?>\n", EXPECTED_17},
  {"perl", "Perl", "#!/usr/bin/perl\nuse strict;\n# greet user\nmy $name = \"world\";\nprint \"hello $name\\n\";\n",
   EXPECTED_18},
  {"lua", "Lua",
   "-- simple sum\nlocal function add(a, b)\n    return a + b\nend\nlocal total = add(2, 3)\nprint(\"sum=\" .. "
   "total)\n",
   EXPECTED_19},
  {"haskell", "Haskell",
   "module Main where\n-- simple sum\nadd :: Int -> Int -> Int\nadd a b = a + b\nmain = print (add 2 3)\n",
   EXPECTED_20},
  {"ocaml", "OCaml",
   "let add a b = a + b\n(* nested (* comment *) block *)\nlet () = print_endline (string_of_int (add 2 3))\n",
   EXPECTED_21},
  {"sml", "Standard ML", "fun add (a: int, b: int) = a + b\n(* nested (* comment *) block *)\nval total = add (2, 3)\n",
   EXPECTED_22},
  {"clojure", "Clojure", "(defn add [a b]\n  (+ a b))\n;; simple comment\n(println \"sum\" (add 2 3))\n", EXPECTED_23},
  {"scheme", "Scheme", "(define (add a b) (+ a b))\n; simple comment\n(display \"sum\")\n(display (add 2 3))\n",
   EXPECTED_24},
  {"lisp", "Common Lisp", "(defun add (a b) (+ a b))\n;; simple comment\n(print \"sum\")\n(print (add 2 3))\n",
   EXPECTED_25},
  {"erlang", "Erlang",
   "-module(demo).\n-export([classify/1]).\n%% simple case\nclassify(N) ->\n    case N > 0 of\n        true -> "
   "\"positive\";\n        false -> \"other\"\n    end.\n",
   EXPECTED_26},
  {"elixir", "Elixir",
   "defmodule Demo do\n  # simple function\n  def add(a, b), do: a + b\n  def run, do: IO.puts(\"sum=#{add(2, "
   "3)}\")\nend\n",
   EXPECTED_27},
  {"julia", "Julia", "function add(a::Int, b::Int)\n    return a + b\nend\ntotal = add(2, 3) # comment\n", EXPECTED_28},
  {"r", "R",
   "# sum a vector\nsum_values <- function(values) {\n  return(sum(values))\n}\nprint(sum_values(c(1, 2, 3)))\n",
   EXPECTED_29},
  {"matlab", "MATLAB", "% compute a sum\nfunction y = add(a, b)\ny = a + b;\nend\nresult = add(2, 3);\n", EXPECTED_30},
  {"octave", "GNU Octave", "% compute a sum\nfunction y = add(a, b)\n  y = a + b;\nendfunction\nresult = add(2, 3);\n",
   EXPECTED_31},
  {"maxima", "Maxima", "/* compute a small expression */\nf(x) := x^2 + 2*x;\nif f(3) > 0 then print(\"positive\");\n",
   EXPECTED_32},
  {"sql", "SQL",
   "-- compute totals\nSELECT name, COUNT(*) AS total\nFROM orders\nWHERE status = 'paid'\nGROUP BY name;\n",
   EXPECTED_33},
  {"bash", "Bash", "#!/usr/bin/env bash\n# print a greeting\nname=\"world\"\necho \"hello $name\"\n", EXPECTED_34},
  {"powershell", "PowerShell",
   "# greet user\n$name = \"world\"\n$total = 2 + 3\nWrite-Output \"hello $name total=$total\"\n", EXPECTED_35},
  {"batch", "Windows Batch", "@echo off\nrem simple greeting\nset NAME=world\necho hello %NAME%\n", EXPECTED_36},
  {"tcmd", "Take Command Script",
   "@echo off\nrem simple script\nset name=World\nset count=2\necho Hello %name% %count%\n", EXPECTED_37},
  {"cmake", "CMake",
   "cmake_minimum_required(VERSION 3.24)\nproject(Demo LANGUAGES CXX)\n# build executable\nadd_executable(demo "
   "main.cpp)\nset(COUNT 42)\n",
   EXPECTED_38},
  {"makefile", "Make", "# build helper\ninclude config.mk\nCC = cc\nall: app\napp: main.o\n\t$(CC) -o app main.o\n",
   EXPECTED_39},
  {"dockerfile", "Dockerfile",
   "FROM alpine:3.20\n# install a shell\nRUN apk add --no-cache bash\nCMD [\"echo\", \"ready\"]\n", EXPECTED_40},
  {"zig", "Zig",
   "const std = @import(\"std\");\npub fn add(a: i32, b: i32) i32 {\n    return a + b;\n}\n// simple sum\n",
   EXPECTED_41},
  {"nim", "Nim", "# add two values\nproc add(a, b: int): int =\n  result = a + b\nlet total = add(2, 3)\n",
   EXPECTED_42},
  {"nix", "Nix", "# simple attribute set\nlet add = a: b: a + b;\nin {\n  total = add 2 3;\n  name = \"demo\";\n}\n",
   EXPECTED_43},
  {"fortran", "Fortran",
   "! simple sum\nprogram sum_demo\n  integer :: total\n  total = 2 + 3\n  print *, \"total\", total\nend program "
   "sum_demo\n",
   EXPECTED_44},
  {"pascal", "Pascal",
   "{ simple sum }\nprogram AddDemo;\nvar\n  a, b, sum: integer;\nbegin\n  a := 2;\n  b := 3;\n  sum := a + b;\n  "
   "writeln('sum=', sum);\nend.\n",
   EXPECTED_45},
  {"ada", "Ada",
   "-- simple sum\nwith Ada.Text_IO; use Ada.Text_IO;\nprocedure Hello is\n   Count : Integer := 2;\nbegin\n   "
   "Put_Line (\"Hello Ada\");\nend Hello;\n",
   EXPECTED_46},
  {"cobol", "COBOL",
   "IDENTIFICATION DIVISION.\nPROGRAM-ID. HELLO.\nPROCEDURE DIVISION.\n    DISPLAY \"HELLO\".\n    STOP RUN.\n",
   EXPECTED_47},
  {"eiffel", "Eiffel",
   "-- simple feature\nclass HELLO\nfeature\n    make\n        do\n            print (\"Hello Eiffel\")\n        "
   "end\nend\n",
   EXPECTED_48},
  {"modula", "Modula-2",
   "MODULE AddDemo;\n(* simple module *)\nVAR a, b, sum: INTEGER;\nBEGIN\n  a := 2;\n  b := 3;\n  sum := a + b;\nEND "
   "AddDemo.\n",
   EXPECTED_49},
  {"smalltalk", "Smalltalk",
   "\"simple sum\"\n| total |\ntotal := 2 + 3.\nTranscript show: 'total='; show: total printString.\n", EXPECTED_50},
  {"forth", "Forth", ": choose ( n -- ) 0 > IF .\" positive\" THEN ;\n\\ print sign\n5 choose\n", EXPECTED_51},
  {"postscript", "PostScript",
   "% simple text\n/Helvetica findfont 12 scalefont setfont\n72 720 moveto\n(hello) show\nshowpage\n", EXPECTED_52},
  {"metapost", "MetaPost", "% draw a path\nbeginfig(1);\ndraw (0,0) -- (2cm,1cm);\nendfig;\n", EXPECTED_53},
  {"asy", "Asymptote", "// draw a circle\nunitsize(1cm);\ndraw(unitcircle, blue);\nlabel(\"circle\", (1,1));\n",
   EXPECTED_54},
  {"pov", "POV-Ray SDL",
   "// simple sphere scene\ncamera { location <0, 1, -5> look_at <0, 0, 0> }\nlight_source { <2, 4, -3> color rgb 1 "
   "}\nsphere { <0, 0, 0>, 1 pigment { color rgb <1, 0, 0> } }\n",
   EXPECTED_55},
  {"csound", "Csound",
   "; simple sine tone\nsr = 44100\nksmps = 64\ninstr 1\n  asig oscili 0.2, 440\n  outs asig, asig\nendin\n",
   EXPECTED_56},
  {"vhdl", "VHDL",
   "-- simple counter\nlibrary ieee;\nuse ieee.std_logic_1164.all;\nentity demo is\n  port(clk : in std_logic);\nend "
   "entity;\n",
   EXPECTED_57},
  {"verilog", "Verilog",
   "// simple module\nmodule demo(input wire clk, output reg q);\nalways @(posedge clk) begin\n  q <= q + "
   "1'b1;\nend\nendmodule\n",
   EXPECTED_58},
  {"specman", "Specman e", "<'\n-- simple struct\nstruct packet {\n    len : uint (bits : 8);\n};\n'>\n", EXPECTED_59},
  {"fcst", "Structured Text (IEC 61131-3)",
   "FUNCTION_BLOCK FB_Add\nVAR\n  a : INT := 2;\n  b : INT := 3;\nEND_VAR\na := a + b;\nEND_FUNCTION_BLOCK\n",
   EXPECTED_60},
  {"gdscript", "GDScript",
   "extends Node\n\nfunc add(a: int, b: int) -> int:\n    return a + b\n\nvar total = add(2, 3)\n", EXPECTED_61},
  {"dart", "Dart",
   "// simple sum\nint add(int a, int b) {\n  return a + b;\n}\nvoid main() {\n  final total = add(2, 3);\n  "
   "print('sum=$total');\n}\n",
   EXPECTED_62},
  {"groovy", "Groovy",
   "// simple closure\ndef add = { a, b -> a + b }\ndef total = add(2, 3)\nprintln \"sum=${total}\"\n", EXPECTED_63},
  {"coffeescript", "CoffeeScript",
   "# compute a sum\nadd = (a, b) -> a + b\ntotal = add 2, 3\nconsole.log \"sum=#{total + 13}\"\n", EXPECTED_64},
  {"raku", "Raku", "use v6;\n# simple greeting\nmy $name = \"world\";\nsay \"hello $name\";\n", EXPECTED_65},
  {"rebol", "Rebol", "REBOL [Title: \"Add\"]\nadd: func [a b] [a + b]\n; simple sum\nprint [\"sum\" add 2 3]\n",
   EXPECTED_66},
  {"tcl", "Tcl", "# add two values\nproc add {a b} {\n    expr {$a + $b}\n}\nputs \"total=[add 2 3]\"\n", EXPECTED_67},
  {"vbscript", "VBScript", "' simple message\nDim name\nname = \"world\"\nMsgBox \"hello \" & name\n", EXPECTED_68},
  {"visualbasic", "Visual Basic",
   "' simple sum\nModule Demo\n    Sub Main()\n        Dim total As Integer = 2 + 3\n        "
   "Console.WriteLine(\"sum=\" & total)\n    End Sub\nEnd Module\n",
   EXPECTED_69},
  {"visualprolog", "Visual Prolog",
   "% simple relation\nclass demo\npredicates\n    add : (integer A, integer B) -> integer Sum\nclauses\n    add(A, B, "
   "A + B).\n",
   EXPECTED_70},
  {"pl/m", "PL/M",
   "/* simple addition */\nadd: PROCEDURE (a, b) BYTE;\nDECLARE (a, b) BYTE;\nRETURN a + b;\nEND add;\n", EXPECTED_71},
  {"flagship", "Flagship", "// simple sum\nPROCEDURE Main\n   LOCAL nSum := 2 + 3\n   ? \"sum=\", nSum\nRETURN\n",
   EXPECTED_72},
  {"scriptol", "Scriptol", "// simple sum\ninteger a = 2\ninteger b = 3\nprint \"sum=\" + (a + b)\n", EXPECTED_73},
  {"oscript", "OScript", "// simple function\nfunction Integer Add(Integer a, Integer b)\n    return a + b\nend\n",
   EXPECTED_74},
  {"magiksf", "Magik", "_package demo\n_proc add(a, b)\n    _return a + 2\n_endproc\n", EXPECTED_75},
  {"kix", "KiXtart", "; simple add\nFunction Add($a, $b)\n    $Add = $a + $b\nEndFunction\n$total = Add(2, 3)\n",
   EXPECTED_76},
  {"kvirc", "KVIrc Script", "# simple alias\nalias add {\n    return $0 + $1\n}\necho \"sum\" $(add(2,3))\n",
   EXPECTED_77},
  {"inno", "Inno Setup Script",
   "; simple setup\n[Setup]\nAppName=Demo\nAppVersion=1.0\n[Files]\nSource: \"hello.txt\"; DestDir: \"{app}\"\n",
   EXPECTED_78},
  {"nsis", "NSIS",
   "; simple installer\nName \"Demo\"\nOutFile \"demo.exe\"\nInstallDir \"$PROGRAMFILES\\\\Demo\"\nSection \"Main\"\n  "
   "  MessageBox MB_OK \"Installed\"\nSectionEnd\n",
   EXPECTED_79},
  {"gui4cli", "Gui4Cli",
   "// simple window\nWindow \"Demo\"\n    Button \"Click\" 10 10 80 24\nStatic \"Hello\" 10 40\nEndWindow\n",
   EXPECTED_80},
  {"apdl", "ANSYS APDL", "! simple beam example\n/PREP7\nET,1,BEAM188\nMP,EX,1,210000\n", EXPECTED_81},
  {"ecl", "ECL", "// simple filter\nIMPORT Std;\nx := 1 + 2;\nOUTPUT(x);\n", EXPECTED_82},
  {"gap", "GAP",
   "# compute a factorial\nfact := function(n)\n    if n = 0 then\n        return 1;\n    fi;\n    return n * fact(n - "
   "1);\nend;\n",
   EXPECTED_83},
  {"blitzbasic", "BlitzBasic",
   "; simple loop\nGraphics 640, 480\nFor x = 1 To 3\n    DrawText \"Hello\", x, 10\nNext\n", EXPECTED_84},
  {"freebasic", "FreeBASIC", "' simple sum\nDim a As Integer = 2\nDim b As Integer = 3\nPrint \"sum=\"; a + b\nSleep\n",
   EXPECTED_85},
  {"powerbasic", "PowerBASIC",
   "' simple sum\n#COMPILE EXE\nFUNCTION PBMAIN() AS LONG\n    LOCAL x AS LONG\n    x = 2 + 3\n    PRINT \"sum=\"; "
   "x\nEND FUNCTION\n",
   EXPECTED_86},
  {"purebasic", "PureBasic", "; simple message\nx = 2 + 3\nMessageRequester(\"Demo\", \"sum=\" + Str(x))\n",
   EXPECTED_87},
  {"clarion", "Clarion",
   "  PROGRAM\n  MAP\n  Add( LONG a, LONG b ), LONG\n  END\nAdd PROCEDURE (LONG a, LONG b)\n  RETURN a + b\n",
   EXPECTED_88},
  {"dataflex", "DataFlex",
   "Use Windows.pkg\n// simple object\nObject oButton is a Button\n    Set Label to \"Hello\"\nEnd_Object\n",
   EXPECTED_89},
  {"baan", "Baan 4GL", "| simple sum\nfunction extern long add(long a, long b)\n{\n    return(a + b);\n}\n",
   EXPECTED_90},
  {"tads3", "TADS 3", "#include <tads.h>\nmain(args)\n{\n    local count = 2;\n    \"Hello, world!\\n\";\n}\n",
   EXPECTED_91},
  {"tal", "TAL", "PROC add(a, b);\nINT a, b;\nBEGIN\n  RETURN a + b;\nEND;\n", EXPECTED_92},
  {"tacl", "TACL", "== simple macro\n?TACL MACRO\n[#SET count 2]\n[#OUTPUT count is [count]]\n", EXPECTED_93},
  {"stata", "Stata", "* summarize values\nclear\nset obs 3\ngen x = _n * 2\ndisplay \"done\"\n", EXPECTED_94},
  {"sas", "SAS", "/* simple sum */\ndata numbers;\n  x = 42;\n  y = x + 1;\nrun;\n", EXPECTED_95},
  {"au3", "AutoIt", "; simple sum\nLocal $a = 2\nLocal $b = 3\nMsgBox(0, \"Demo\", \"sum=\" & ($a + $b))\n",
   EXPECTED_96},
  {"abl", "Progress ABL",
   "/* simple sum */\nDEFINE VARIABLE total AS INTEGER NO-UNDO.\ntotal = 2 + 3.\nDISPLAY \"sum=\" total.\n",
   EXPECTED_97},
  {"cil", "CIL",
   ".method public static int32 Add(int32 a, int32 b) cil managed\n{\n    ldarg.0\n    ldarg.1\n    add\n    ret\n}\n",
   EXPECTED_98},
  {"asm", "Assembly (x86)", "; simple addition\n.global add_two\nadd_two:\n    mov eax, edi\n    add eax, 2\n    ret\n",
   EXPECTED_99},
};
