/*
 * ============================================================
 *  MiniC Bison 文法 (minic.y)
 * ============================================================
 *
 *  本文件是 MiniC 编译前端的 Bison 语法描述。它的职责是：
 *    1. 声明终结符（token）和非终结符的类型；
 *    2. 用产生式规则定义 MiniC 的完整语法；
 *    3. 在每条归约动作中构造对应的 AST 结点。
 *
 *  文件整体结构：
 *    - %code requires  ：同时被 parser 内部和外部引用者需要的头文件；
 *    - %code           ：仅在 parser 实现（minic.tab.c）中使用的代码，
 *                        包括辅助函数和位置宏；
 *    - Bison 声明区    ：%define、%union、%token、%type、%destructor 等；
 *    - %% ... %%       ：产生式规则与归约动作；
 *    - 第二个 %% 之后  ：yyerror()，命令行驱动位于 src/driver/。
 *
 *  Bison 会把本文件翻译成 minic.tab.c；Flex 生成的词法分析器
 *  （lex.yy.c）通过 yylex() 向 parser 提供 token 流。
 *  两者合在一起构成 MiniC 的"解析阶段"，输出是一棵完整的 AST。
 * ============================================================
 */

/*
 * %code requires 块中的 #include 会同时出现在：
 *   - 生成的 parser 实现（minic.tab.c）中；
 *   - 任何通过 #include "minic.tab.h" 使用 YYSTYPE/YYLTYPE 的外部代码中。
 *
 * 因此这里只放"类型定义所必需"的头文件。
 * parser 实现私有的标准库依赖放在下面的 %code 块中；打印、语义和后端依赖不进入此文件。
 */
%code requires {
#include "ast.h"
#include "lexer.h"
}

/*
 * %code 块中的代码只出现在生成的 minic.tab.c 中，不会被外部文件看到。
 * 这里放归约动作所需的头文件、辅助函数和宏定义；CLI 不进入此翻译单元。
 */
%code {
#include <stdio.h>

/* 仅在语法动作内展开；分配失败按 Bison 的内存不足路径退出。 */
#define AST_REQUIRE(value) do { if ((value) == NULL) YYNOMEM; } while (0)

/*
 * YYLLOC_DEFAULT —— Bison 的位置追踪宏
 *
 * Bison 在每次归约时自动计算左值 @$$ 的源位置：
 *   - Count > 0（右侧有符号）：位置从第一个符号的起点跨到最后一个符号的终点；
 *   - Count == 0（空产生式）：位置退化为一个零宽点（begin == end）。
 *
 * 这样每个 AST 结点都能记住它在源文件中对应的精确区间，
 * 后续的名字解析、静态语义和诊断信息都可以直接引用。
 */
#define YYLLOC_DEFAULT(Current, Rhs, Count)                                    \
    do {                                                                       \
        if ((Count) != 0) {                                                    \
            (Current).file = YYRHSLOC((Rhs), 1).file;                          \
            (Current).begin = YYRHSLOC((Rhs), 1).begin;                        \
            (Current).end = YYRHSLOC((Rhs), (Count)).end;                      \
        } else {                                                               \
            (Current).file = YYRHSLOC((Rhs), 0).file;                          \
            (Current).begin = YYRHSLOC((Rhs), 0).end;                          \
            (Current).end = YYRHSLOC((Rhs), 0).end;                            \
        }                                                                      \
    } while (0)

/*
 * Flex 可重入扫描器的接口声明；管理接口已经集中在 lexer.h。
 *
 * yylex()              ：yyparse 每次需要一个 token 时调用它；
 * yylex_init_extra()   ：分配并初始化扫描器，同时绑定自定义的 LexerState
 *                         （借用编译上下文，保存文件编号和扫描位置）；
 * yylex_destroy()      ：释放扫描器占用的资源；
 * yyset_in()           ：把扫描器的输入流切换到指定的 FILE*（文件或 stdin）。
 */
int yylex(YYSTYPE *value, YYLTYPE *location, yyscan_t scanner);

/*
 * 辅助函数：把词法阶段已经解析好的整数字面量信息包装成 AST 结点。
 * 词法分析器（Flex）负责识别进制、文本和 uint64_t 溢出；
 * MiniC 的 32 位范围和负号特例留给后续静态语义检查。
 * 这里只是把 LexerState 传出的 AstIntegerLexeme 转交给 AST 构造函数。
 */
static AstNode *integer_node(AstContext *context, AstIntegerLexeme lexeme,
                             SourceSpan span)
{
    return (AstNode *)ast_make_integer_expr(
        context, lexeme.text, lexeme.base, lexeme.magnitude,
        lexeme.magnitude_overflow, span);
}

/*
 * 辅助函数：创建一个只含一个元素的结点列表。
 * 文法中大量"列表"非终结符（参数列表、语句列表等）的第一个元素
 * 都需要先建表再追加，这个函数把两步合为一步。
 */
static AstNodeList *new_list_with(AstContext *context, AstNode *node)
{
    AstNodeList *list = ast_node_list_new(context);

    if (list != NULL && !ast_node_list_append(context, list, node)) {
        return NULL;
    }
    return list;
}

/*
 * yyerror：Bison 检测到语法错误时调用的回调。
 * location 是出错位置的 SourceSpan，message 是 Bison 生成的错误描述。
 * 这里只做前向声明，实际定义在第二个 %% 之后。
 */
void yyerror(SourceSpan *location, AstContext *context, yyscan_t scanner,
             const char *message);
}

/* ============================================================
 *  Bison 声明区
 * ============================================================ */

/*
 * parse.error detailed ：遇到语法错误时输出详细的诊断（如"unexpected token"）；
 * api.pure full        ：生成可重入（reentrant）的 parser，不使用全局变量；
 * api.location.type    ：把位置类型指定为我们自己的 SourceSpan；
 * %locations           ：启用位置追踪，使每个符号都有 @$ 可用；
 * %expect 0            ：声明文法应当没有 shift/reduce 或 reduce/reduce 冲突。
 *                         如果将来有人引入新冲突，Bison 会在编译时报警告。
 */
%define parse.error detailed
%define api.pure full
%define api.location.type {SourceSpan}
%locations
%expect 0

/*
 * %parse-param：这些参数会附加到 yyparse() 的形参列表中。
 * 每次归约动作都可以直接使用 context 和 scanner。
 *
 * %lex-param：这些参数会传递给 yylex()，但不会出现在 yyparse() 签名中。
 * Flex 的可重入扫描器需要 scanner 句柄来维护内部状态。
 */
%parse-param {AstContext *context}
%parse-param {yyscan_t scanner}
%lex-param {yyscan_t scanner}

/*
 * %union 定义语义值（$$/$1/$2/...）的类型集合。
 * 每个 token 和非终结符通过 %token <成员名> 或 %type <成员名>
 * 指定自己使用 union 中的哪一个成员。
 *
 * 六个成员的由来：
 *   token 层——text 携带标识符名字，integer 携带整数字面量的进制、
 *              数值和溢出信息；
 *   归约层——node 是各类表达式和语句的 AST 子树，list 是声明序列、
 *            参数序列、语句序列等有序列表，type_spec 是 int/short/char
 *            的类型标记，mmio_address 是 MiniC 特有的 $addr 中间表示。
 * 多一个冗余，少一个不够。
 */
%union {
    const char *text;
    AstIntegerLexeme integer;
    AstNode *node;
    AstNodeList *list;
    AstMmioAddress *mmio_address;
    AstTypeSpec type_spec;
}

/*
 * %token 声明终结符（token）。
 * 尖括号中的名字表示该 token 的语义值取 %union 的哪个成员。
 *
 * - IDENTIFIER 和 INTEGER_LITERAL 携带语义值（名字文本 / 整数信息）；
 * - 关键字（void、int、if 等）和运算符 token 不携带语义值，
 *   它们的含义完全由 token 编号决定。
 *
 * INVALID_TOKEN 是词法分析器遇到无法识别的字符时返回的哨兵 token。
 * URSHIFT 对应 MiniC 扩展的 >>>（无符号右移）运算符。
 */
%token <text> IDENTIFIER
%token <integer> INTEGER_LITERAL
%token INVALID_TOKEN
%token VOID INT SHORT CHAR
%token IF ELSE WHILE BREAK CONTINUE RETURN
%token INC DEC EQ NE LE GE LAND LOR LSHIFT RSHIFT URSHIFT

/*
 * %type 声明非终结符的语义值类型。
 * 例如 translation_unit 的 $$ 是 AstNode *，
 * external_declaration_list 的 $$ 是 AstNodeList *。
 *
 * 表达式的各层非终结符（logical_or_expression 等）都是 <node>，
 * 因为每种表达式最终都对应一棵 AST 子树。
 */
%type <node> translation_unit external_declaration object_declaration
%type <node> function_body statement compound_statement expression_statement
%type <node> selection_statement iteration_statement jump_statement
%type <node> expression logical_or_expression logical_and_expression
%type <node> inclusive_or_expression exclusive_or_expression and_expression
%type <node> equality_expression relational_expression shift_expression
%type <node> additive_expression multiplicative_expression unary_expression
%type <node> primary_expression parameter_declaration
%type <list> external_declaration_list parameter_clause parameter_list
%type <list> local_declaration_list statement_list
%type <list> argument_expression_list_opt argument_expression_list
%type <type_spec> object_type
%type <mmio_address> mmio_address

/*
 * %destructor —— 语法错误时的内存回收
 *
 * 当 parser 遇到语法错误并丢弃栈上的符号时，Bison 会为每个被丢弃的
 * 符号调用对应的 %destructor。本项目的节点和列表归 arena 所有，
 * 丢弃符号不逐个 free，统一在 ast_context_destroy 中释放。
 *
 * 按 %union 成员类型分组声明：
 *   - <text>、<integer>、<mmio_address>：值由 arena 或调用者管理，这里无需释放；
 *   - <node>：调用 ast_discard_node，不单独释放 arena 子树；
 *   - <list>：调用 ast_discard_list，不单独释放 arena 列表。
 */
%destructor { (void)context; (void)$$; } <text> <integer>
%destructor { ast_discard_node(context, $$); } <node>
%destructor { ast_discard_list(context, $$); } <list>
%destructor { (void)context; (void)$$; } <mmio_address>

/*
 * 悬空 else（dangling else）的消歧
 *
 * 经典问题：if (e1) if (e2) s1; else s2;
 * 这里的 else 既可以匹配内层 if(e2)，也可以匹配外层 if(e1)。
 *
 * C 语言和 MiniC 都采用"else 匹配最近的 if"规则。
 * 我们用 Bison 的 %precedence 声明来消除这个 shift/reduce 冲突：
 *   - IF_WITHOUT_ELSE 的优先级低于 ELSE；
 *   - 当 parser 面临"是归约无 else 的 if，还是移入 ELSE"的选择时，
 *     更高的 ELSE 优先级会让 parser 选择移入，即把 else 绑定到最近的 if。
 *
 * 注意：表达式的优先级/结合性不是用 %left/%precedence 声明的，
 * 而是通过把不同优先级的运算符拆成不同的非终结符来"结构性编码"
 * （见下面的 expression 层级）。
 */
%precedence IF_WITHOUT_ELSE
%precedence ELSE

/* 每次解析先清除根指针，避免失败时暴露上一棵树。 */
%initial-action { context->root = NULL; }

%start translation_unit

%%
/* ============================================================
 *  产生式规则
 * ============================================================
 *
 *  下面的规则按"声明 → 语句 → 表达式"的顺序组织。
 *
 *  每条归约动作中的 $$ 是归约后左值非终结符的语义值，
 *  $1、$2、... 是右侧各符号的语义值，@$、@1、@2、... 是对应的源位置。
 *
 *  大多数归约动作都是调用 ast_make_xxx() 构造对应的 AST 结点，
 *  模式非常统一，因此不再逐条注释。
 * ============================================================ */

/* ---------- 翻译单元与顶层声明 ---------- */

/*
 * translation_unit 是文法的起始符号（%start），
 * 代表整个源文件。一棵 AST 的根结点包含所有顶层声明的列表。
 */
translation_unit
    : external_declaration_list
      {
          $$ = (AstNode *)ast_make_translation_unit(context, $1, @$);
          AST_REQUIRE($$);
          context->root = $$;
      }
    ;

/*
 * 顶层声明列表：左递归定义，使 Bison 用 O(1) 的追加操作构建列表，
 * 而不是右递归产生的深层嵌套。
 */
external_declaration_list
    : external_declaration
      {
          $$ = new_list_with(context, $1);
          AST_REQUIRE($$);
      }
    | external_declaration_list external_declaration
      {
          if (!ast_node_list_append(context, $1, $2)) YYNOMEM;
          $$ = $1;
          AST_REQUIRE($$);
      }
    ;

/*
 * external_declaration 表示"翻译单元顶层声明"，包括：
 * - 全局标量对象声明（int x;）；
 * - 全局数组对象声明（int a[10];）；
 * - 函数原型（int f(int x);）；
 * - 函数定义（int f(int x) { ... }）。
 *
 * void 函数单独列出，因为 void 不是 object_type（不能声明 void 变量）。
 */
external_declaration
    : object_type IDENTIFIER ';'
      {
          $$ = (AstNode *)ast_make_var_decl(context, $1, $2, @$);
          AST_REQUIRE($$);
      }
    | object_type IDENTIFIER '[' INTEGER_LITERAL ']' ';'
      {
          AstNode *length = integer_node(context, $4, @4);
          $$ = (AstNode *)ast_make_array_decl(
              context, $1, $2, (AstIntegerExpr *)length, @$);
          AST_REQUIRE($$);
      }
    | object_type IDENTIFIER '(' parameter_clause ')' ';'
      {
          $$ = (AstNode *)ast_make_function_decl(context, $1, $2, $4, @$);
          AST_REQUIRE($$);
      }
    | object_type IDENTIFIER '(' parameter_clause ')' function_body
      {
          $$ = (AstNode *)ast_make_function_def(
              context, $1, $2, $4, (AstCompoundStmt *)$6, @$);
          AST_REQUIRE($$);
      }
    | VOID IDENTIFIER '(' parameter_clause ')' ';'
      {
          $$ = (AstNode *)ast_make_function_decl(
              context, AST_TYPE_VOID, $2, $4, @$);
          AST_REQUIRE($$);
      }
    | VOID IDENTIFIER '(' parameter_clause ')' function_body
      {
          $$ = (AstNode *)ast_make_function_def(
              context, AST_TYPE_VOID, $2, $4, (AstCompoundStmt *)$6, @$);
          AST_REQUIRE($$);
      }
    ;

object_type
    : INT   { $$ = AST_TYPE_INT; }
    | SHORT { $$ = AST_TYPE_SHORT; }
    | CHAR  { $$ = AST_TYPE_CHAR; }
    ;

object_declaration
    : object_type IDENTIFIER ';'
      {
          $$ = (AstNode *)ast_make_var_decl(context, $1, $2, @$);
          AST_REQUIRE($$);
      }
    | object_type IDENTIFIER '[' INTEGER_LITERAL ']' ';'
      {
          AstNode *length = integer_node(context, $4, @4);
          $$ = (AstNode *)ast_make_array_decl(
              context, $1, $2, (AstIntegerExpr *)length, @$);
          AST_REQUIRE($$);
      }
    ;

/*
 * parameter_clause：函数的形参表。
 * MiniC 要求无参函数写为 f(void)，不能写为 f()；
 * 因此 (void) 产生一个空列表，而不是"可选参数列表"。
 */
parameter_clause
    : VOID
      {
          $$ = ast_node_list_new(context);
          AST_REQUIRE($$);
      }
    | parameter_list
      {
          $$ = $1;
          AST_REQUIRE($$);
      }
    ;

parameter_list
    : parameter_declaration
      {
          $$ = new_list_with(context, $1);
          AST_REQUIRE($$);
      }
    | parameter_list ',' parameter_declaration
      {
          if (!ast_node_list_append(context, $1, $3)) YYNOMEM;
          $$ = $1;
          AST_REQUIRE($$);
      }
    ;

parameter_declaration
    : object_type IDENTIFIER
      {
          $$ = (AstNode *)ast_make_param_decl(
              context, $1, $2, AST_PARAM_SCALAR, NULL, @$);
          AST_REQUIRE($$);
      }
    | object_type IDENTIFIER '[' INTEGER_LITERAL ']'
      {
          AstNode *length = integer_node(context, $4, @4);
          $$ = (AstNode *)ast_make_param_decl(
              context, $1, $2, AST_PARAM_ARRAY,
              (AstIntegerExpr *)length, @$);
          AST_REQUIRE($$);
      }
    ;

/* ---------- 函数体与局部声明 ---------- */

/*
 * function_body：函数体是一个复合语句（compound statement），
 * 由"局部声明列表 + 语句列表"组成。
 * MiniC 要求所有局部声明出现在语句之前（与 C89 一致）。
 */
function_body
    : '{' local_declaration_list statement_list '}'
      {
          $$ = (AstNode *)ast_make_compound_stmt(context, $2, $3, @$);
          AST_REQUIRE($$);
      }
    ;

/*
 * local_declaration_list：函数体内的局部对象声明。
 * %empty 表示"没有声明"也是合法的（空列表）。
 *
 * 注意：这里复用了 external_declaration 下面的 object_declaration
 *  非终结符，它只允许标量和数组声明，不允许函数声明。
 */
local_declaration_list
    : %empty
      {
          $$ = ast_node_list_new(context);
          AST_REQUIRE($$);
      }
    | local_declaration_list object_declaration
      {
          if (!ast_node_list_append(context, $1, $2)) YYNOMEM;
          $$ = $1;
          AST_REQUIRE($$);
      }
    ;

/*
 * statement_list：语句序列。同样用左递归 + %empty 定义。
 */
statement_list
    : %empty
      {
          $$ = ast_node_list_new(context);
          AST_REQUIRE($$);
      }
    | statement_list statement
      {
          if (!ast_node_list_append(context, $1, $2)) YYNOMEM;
          $$ = $1;
          AST_REQUIRE($$);
      }
    ;

/* ---------- 语句 ---------- */

statement
    : expression_statement { $$ = $1;
          AST_REQUIRE($$); }
    | compound_statement   { $$ = $1;
          AST_REQUIRE($$); }
    | selection_statement  { $$ = $1;
          AST_REQUIRE($$); }
    | iteration_statement  { $$ = $1;
          AST_REQUIRE($$); }
    | jump_statement       { $$ = $1;
          AST_REQUIRE($$); }
    ;

/*
 * compound_statement：花括号包围的语句序列。
 * 注意这里与 function_body 的区别：
 *   - function_body 允许在语句前声明局部对象；
 *   - compound_statement（嵌套的块）不允许声明，只有语句。
 * 这是 MiniC 对 C 语言的简化——只有函数体支持"声明+语句"的混合。
 */
compound_statement
    : '{' statement_list '}'
      {
          AstNodeList *declarations = ast_node_list_new(context);
          $$ = (AstNode *)ast_make_compound_stmt(context, declarations, $2, @$);
          AST_REQUIRE($$);
      }
    ;

/*
 * expression_statement：以分号结尾的语句。
 *
 * 关键设计：赋值（=）不是表达式运算符，而是在语句层直接识别。
 * 这意味着 MiniC 不支持 `a = b = 3` 这样的链式赋值，
 * 但表达式内仍可含函数调用和前缀自增/自减。赋值目标只能是：
 *   - 简单变量名（x = ...）；
 *   - 数组元素（a[i] = ...）；
 *   - MMIO 端口（$addr = ...）。
 *
 * 这种简化让 AST 能清晰区分"计算表达式"和"修改存储"两类操作。
 */
expression_statement
    : ';'
      {
          $$ = ast_make_empty_stmt(context, @$);
          AST_REQUIRE($$);
      }
    | expression ';'
      {
          $$ = (AstNode *)ast_make_expr_stmt(context, $1, @$);
          AST_REQUIRE($$);
      }
    | IDENTIFIER '=' expression ';'
      {
          AstNode *target = (AstNode *)ast_make_name_expr(context, $1, @1);
          $$ = (AstNode *)ast_make_assign_stmt(context, target, $3, @$);
          AST_REQUIRE($$);
      }
    | IDENTIFIER '[' expression ']' '=' expression ';'
      {
          AstNode *target = (AstNode *)ast_make_array_subscript_expr(
              context, $1, $3, source_span_join(@1, @4));
          $$ = (AstNode *)ast_make_assign_stmt(context, target, $6, @$);
          AST_REQUIRE($$);
      }
    | '$' mmio_address '=' expression ';'
      {
          AstNode *target = (AstNode *)ast_make_mmio_location(
              context, $2, source_span_join(@1, @2));
          $$ = (AstNode *)ast_make_assign_stmt(context, target, $4, @$);
          AST_REQUIRE($$);
      }
    ;

/*
 * selection_statement：if / if-else。
 *
 * %prec IF_WITHOUT_ELSE 告诉 Bison：第一条规则使用 IF_WITHOUT_ELSE 的优先级
 * 来决定是否移入 ELSE。由于 ELSE 的优先级更高，parser 总是选择移入，
 * 从而实现"else 匹配最近的 if"。详见上方 %precedence 的注释。
 */
selection_statement
    : IF '(' expression ')' statement %prec IF_WITHOUT_ELSE
      {
          $$ = (AstNode *)ast_make_if_stmt(context, $3, $5, NULL, @$);
          AST_REQUIRE($$);
      }
    | IF '(' expression ')' statement ELSE statement
      {
          $$ = (AstNode *)ast_make_if_stmt(context, $3, $5, $7, @$);
          AST_REQUIRE($$);
      }
    ;

iteration_statement
    : WHILE '(' expression ')' statement
      {
          $$ = (AstNode *)ast_make_while_stmt(context, $3, $5, @$);
          AST_REQUIRE($$);
      }
    ;

jump_statement
    : BREAK ';'
      {
          $$ = ast_make_break_stmt(context, @$);
          AST_REQUIRE($$);
      }
    | CONTINUE ';'
      {
          $$ = ast_make_continue_stmt(context, @$);
          AST_REQUIRE($$);
      }
    | RETURN ';'
      {
          $$ = (AstNode *)ast_make_return_stmt(context, NULL, @$);
          AST_REQUIRE($$);
      }
    | RETURN expression ';'
      {
          $$ = (AstNode *)ast_make_return_stmt(context, $2, @$);
          AST_REQUIRE($$);
      }
    ;

/* ---------- 表达式 ---------- */

/*
 * 表达式的优先级和结合性通过"分层非终结符"结构性编码：
 * 每一层只处理一种优先级，左递归保证左结合。
 *
 * 从低到高：
 *   ||  →  &&  →  |  →  ^  →  &  →  == !=  →  < > <= >=
 *   →  << >> >>>  →  + -  →  * / %  →  一元前缀
 *
 * 这种写法等价于用 %left 声明优先级，但不依赖 Bison 的冲突解决机制，
 * 因此 %expect 0 可以保持成立。
 */
expression
    : logical_or_expression { $$ = $1;
          AST_REQUIRE($$); }
    ;

logical_or_expression
    : logical_and_expression { $$ = $1;
          AST_REQUIRE($$); }
    | logical_or_expression LOR logical_and_expression
      {
          $$ = (AstNode *)ast_make_binary_expr(
              context, AST_BINARY_LOGICAL_OR, $1, $3, @$);
          AST_REQUIRE($$);
      }
    ;

logical_and_expression
    : inclusive_or_expression { $$ = $1;
          AST_REQUIRE($$); }
    | logical_and_expression LAND inclusive_or_expression
      {
          $$ = (AstNode *)ast_make_binary_expr(
              context, AST_BINARY_LOGICAL_AND, $1, $3, @$);
          AST_REQUIRE($$);
      }
    ;

inclusive_or_expression
    : exclusive_or_expression { $$ = $1;
          AST_REQUIRE($$); }
    | inclusive_or_expression '|' exclusive_or_expression
      {
          $$ = (AstNode *)ast_make_binary_expr(
              context, AST_BINARY_BIT_OR, $1, $3, @$);
          AST_REQUIRE($$);
      }
    ;

exclusive_or_expression
    : and_expression { $$ = $1;
          AST_REQUIRE($$); }
    | exclusive_or_expression '^' and_expression
      {
          $$ = (AstNode *)ast_make_binary_expr(
              context, AST_BINARY_BIT_XOR, $1, $3, @$);
          AST_REQUIRE($$);
      }
    ;

and_expression
    : equality_expression { $$ = $1;
          AST_REQUIRE($$); }
    | and_expression '&' equality_expression
      {
          $$ = (AstNode *)ast_make_binary_expr(
              context, AST_BINARY_BIT_AND, $1, $3, @$);
          AST_REQUIRE($$);
      }
    ;

equality_expression
    : relational_expression { $$ = $1;
          AST_REQUIRE($$); }
    | equality_expression EQ relational_expression
      {
          $$ = (AstNode *)ast_make_binary_expr(context, AST_BINARY_EQ,
                                                $1, $3, @$);
          AST_REQUIRE($$);
      }
    | equality_expression NE relational_expression
      {
          $$ = (AstNode *)ast_make_binary_expr(context, AST_BINARY_NE,
                                                $1, $3, @$);
          AST_REQUIRE($$);
      }
    ;

relational_expression
    : shift_expression { $$ = $1;
          AST_REQUIRE($$); }
    | relational_expression '<' shift_expression
      {
          $$ = (AstNode *)ast_make_binary_expr(context, AST_BINARY_LT,
                                                $1, $3, @$);
          AST_REQUIRE($$);
      }
    | relational_expression '>' shift_expression
      {
          $$ = (AstNode *)ast_make_binary_expr(context, AST_BINARY_GT,
                                                $1, $3, @$);
          AST_REQUIRE($$);
      }
    | relational_expression LE shift_expression
      {
          $$ = (AstNode *)ast_make_binary_expr(context, AST_BINARY_LE,
                                                $1, $3, @$);
          AST_REQUIRE($$);
      }
    | relational_expression GE shift_expression
      {
          $$ = (AstNode *)ast_make_binary_expr(context, AST_BINARY_GE,
                                                $1, $3, @$);
          AST_REQUIRE($$);
      }
    ;

/*
 * 三种移位运算符同级、左结合，优先级低于加减：
 *   <<   左移（LSHIFT）
 *   >>   算术右移（RSHIFT），高位补符号位
 *   >>>  逻辑右移（URSHIFT），高位补 0
 *
 * >>> 是 MiniC 的扩展运算符。词法分析器（minic.l）按最长匹配
 * 先识别 >>>，再识别 >>，因此不会产生歧义。
 */
shift_expression
    : additive_expression { $$ = $1;
          AST_REQUIRE($$); }
    | shift_expression LSHIFT additive_expression
      {
          $$ = (AstNode *)ast_make_binary_expr(
              context, AST_BINARY_SHIFT_LEFT, $1, $3, @$);
          AST_REQUIRE($$);
      }
    | shift_expression RSHIFT additive_expression
      {
          $$ = (AstNode *)ast_make_binary_expr(
              context, AST_BINARY_SHIFT_RIGHT_ARITHMETIC, $1, $3, @$);
          AST_REQUIRE($$);
      }
    | shift_expression URSHIFT additive_expression
      {
          $$ = (AstNode *)ast_make_binary_expr(
              context, AST_BINARY_SHIFT_RIGHT_LOGICAL, $1, $3, @$);
          AST_REQUIRE($$);
      }
    ;

additive_expression
    : multiplicative_expression { $$ = $1;
          AST_REQUIRE($$); }
    | additive_expression '+' multiplicative_expression
      {
          $$ = (AstNode *)ast_make_binary_expr(context, AST_BINARY_ADD,
                                                $1, $3, @$);
          AST_REQUIRE($$);
      }
    | additive_expression '-' multiplicative_expression
      {
          $$ = (AstNode *)ast_make_binary_expr(context, AST_BINARY_SUB,
                                                $1, $3, @$);
          AST_REQUIRE($$);
      }
    ;

multiplicative_expression
    : unary_expression { $$ = $1;
          AST_REQUIRE($$); }
    | multiplicative_expression '*' unary_expression
      {
          $$ = (AstNode *)ast_make_binary_expr(context, AST_BINARY_MUL,
                                                $1, $3, @$);
          AST_REQUIRE($$);
      }
    | multiplicative_expression '/' unary_expression
      {
          $$ = (AstNode *)ast_make_binary_expr(context, AST_BINARY_DIV,
                                                $1, $3, @$);
          AST_REQUIRE($$);
      }
    | multiplicative_expression '%' unary_expression
      {
          $$ = (AstNode *)ast_make_binary_expr(context, AST_BINARY_REM,
                                                $1, $3, @$);
          AST_REQUIRE($$);
      }
    ;

/*
 * 一元前缀运算符：右递归（自然右结合），优先级最低的一元层。
 *
 * 前缀 ++/-- 只允许出现在表达式位置（不在赋值目标侧），
 * 因此放在一元表达式中而不是语句中。
 *
 * '$' mmio_address 是 MiniC 特有的 MMIO 读取语法：
 *   $0xfffffc00    —— 用常量地址读取端口
 *   $KEY_STATUS    —— 用预定义名称读取端口
 * 对应的赋值语法（$addr = expr）在 expression_statement 中处理。
 */
unary_expression
    : primary_expression { $$ = $1;
          AST_REQUIRE($$); }
    | '+' unary_expression
      {
          $$ = (AstNode *)ast_make_unary_expr(context, AST_UNARY_PLUS,
                                               $2, @$);
          AST_REQUIRE($$);
      }
    | '-' unary_expression
      {
          $$ = (AstNode *)ast_make_unary_expr(context, AST_UNARY_NEGATE,
                                               $2, @$);
          AST_REQUIRE($$);
      }
    | '!' unary_expression
      {
          $$ = (AstNode *)ast_make_unary_expr(
              context, AST_UNARY_LOGICAL_NOT, $2, @$);
          AST_REQUIRE($$);
      }
    | '~' unary_expression
      {
          $$ = (AstNode *)ast_make_unary_expr(
              context, AST_UNARY_BITWISE_NOT, $2, @$);
          AST_REQUIRE($$);
      }
    | INC unary_expression
      {
          $$ = (AstNode *)ast_make_unary_expr(
              context, AST_UNARY_PRE_INCREMENT, $2, @$);
          AST_REQUIRE($$);
      }
    | DEC unary_expression
      {
          $$ = (AstNode *)ast_make_unary_expr(
              context, AST_UNARY_PRE_DECREMENT, $2, @$);
          AST_REQUIRE($$);
      }
    | '$' mmio_address
      {
          $$ = (AstNode *)ast_make_mmio_read_expr(context, $2, @$);
          AST_REQUIRE($$);
      }
    ;

/*
 * mmio_address：MMIO 端口地址的两种形式。
 *   - 整数形式（$0xfffffc00）：语法阶段只记录位模式，
 *     静态语义阶段才检查地址是否合法、是否对齐、是否可读写；
 *   - 名称形式（$KEY_STATUS）：语法阶段只记录名字文本，
 *     名字解析阶段查预定义端口目录来确认它是否存在。
 *
 * 语法层不做任何端口语义检查——这是后续阶段的职责。
 */
mmio_address
    : INTEGER_LITERAL
      {
          AstNode *integer = integer_node(context, $1, @1);
          $$ = ast_make_mmio_integer_address(
              context, (AstIntegerExpr *)integer, @$);
          AST_REQUIRE($$);
      }
    | IDENTIFIER
      {
          $$ = ast_make_mmio_name_address(context, $1, @$);
          AST_REQUIRE($$);
      }
    ;

/*
 * primary_expression：表达式的"原子"成分。
 *
 * 注意：数组下标 a[i] 和函数调用 f(x) 都出现在这一层，
 * 而不是作为独立的后缀运算符。这是因为它们紧跟在名字后面，
 * 不会与其他运算符产生优先级冲突。
 */
primary_expression
    : IDENTIFIER
      {
          $$ = (AstNode *)ast_make_name_expr(context, $1, @$);
          AST_REQUIRE($$);
      }
    | INTEGER_LITERAL
      {
          $$ = integer_node(context, $1, @$);
          AST_REQUIRE($$);
      }
    | IDENTIFIER '[' expression ']'
      {
          $$ = (AstNode *)ast_make_array_subscript_expr(
              context, $1, $3, @$);
          AST_REQUIRE($$);
      }
    | IDENTIFIER '(' argument_expression_list_opt ')'
      {
          $$ = (AstNode *)ast_make_call_expr(context, $1, $3, @$);
          AST_REQUIRE($$);
      }
    | '(' expression ')'
      {
          $$ = (AstNode *)ast_make_paren_expr(context, $2, @$);
          AST_REQUIRE($$);
      }
    ;

argument_expression_list_opt
    : %empty
      {
          $$ = ast_node_list_new(context);
          AST_REQUIRE($$);
      }
    | argument_expression_list
      {
          $$ = $1;
          AST_REQUIRE($$);
      }
    ;

argument_expression_list
    : expression
      {
          $$ = new_list_with(context, $1);
          AST_REQUIRE($$);
      }
    | argument_expression_list ',' expression
      {
          if (!ast_node_list_append(context, $1, $3)) YYNOMEM;
          $$ = $1;
          AST_REQUIRE($$);
      }
    ;

%%

/* ============================================================================
 * 语法诊断；CLI、语义分析和后端均不进入 parser 翻译单元。
 * ============================================================================ */

/*
 * yyerror：Bison 在检测到语法错误时调用。
 * 参数 location 是出错位置的 SourceSpan，由 Bison 自动传入。
 * 输出格式为"文件名:行:列: Bison 消息"；消息本身已有 syntax error 前缀。
 */
void yyerror(SourceSpan *location, AstContext *context, yyscan_t scanner,
             const char *message)
{
    const char *file_name = source_file_name(&context->source_files,
                                             location->file);
    (void)scanner;
    fprintf(stderr, "%s:%u:%u: %s\n",
            file_name == NULL ? "<unknown>" : file_name,
            location->begin.line, location->begin.column, message);
}
