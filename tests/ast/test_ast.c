/**
 * MiniC AST 单元与真实解析集成测试
 *
 * 结构断言用于证明优先级和节点关系；输出比较用于证明稳定性。
 * 非法语法用例预期产生诊断。名称、类型、入口和控制流语义错误不在本阶段拒绝。
 */
#include "ast.h"
#include "ast_print.h"
#include "ast_dot.h"
#include "parser.h"
#include "ast_internal.h"
#include <stdlib.h>
#include <string.h>

#define CHECK(condition) do { if (!(condition)) { \
    fprintf(stderr, "%s:%d: check failed: %s\n", __func__, __LINE__, #condition); return false; \
} } while (0)

static const SourceSpan test_span = {1, {1, 1}, {1, 2}};

static MinicParseStatus parse_text(AstContext *context, const char *text, const char *name)
{
    FILE *input = tmpfile();
    MinicParseStatus status;
    size_t length = strlen(text);
    if (input == NULL) return MINIC_PARSE_RESOURCE_ERROR;
    if (fwrite(text, 1, length, input) != length || fseek(input, 0, SEEK_SET) != 0) {
        fclose(input); return MINIC_PARSE_RESOURCE_ERROR;
    }
    status = minic_parse_stream(context, input, name);
    fclose(input);
    return status;
}

static AstNode *item_at(const AstNodeList *list, size_t index)
{
    const AstNodeListItem *item = list->head;
    while (item != NULL && index != 0) { item = item->next; index--; }
    return item == NULL ? NULL : item->node;
}

static AstCompoundStmt *main_body(AstContext *context)
{
    AstTranslationUnit *unit = (AstTranslationUnit *)context->root;
    AstFunctionDef *function = (AstFunctionDef *)unit->declarations->tail->node;
    return function->body;
}

static char *read_stream(FILE *stream)
{
    long size;
    char *text;
    if (fflush(stream) != 0 || fseek(stream, 0, SEEK_END) != 0 || (size = ftell(stream)) < 0) return NULL;
    text = malloc((size_t)size + 1);
    if (text == NULL) return NULL;
    rewind(stream);
    if (fread(text, 1, (size_t)size, stream) != (size_t)size) { free(text); return NULL; }
    text[size] = '\0';
    return text;
}

static bool test_node_list_and_constructors(void)
{
    AstContext context;
    AstNodeList *list;
    AstIntegerExpr *integer;
    AstNode *statement;
    AstTranslationUnit *unit;
    SourceSpan joined;
    size_t index;
    CHECK(ast_context_init(&context, 64));
    CHECK(source_file_add(&context.source_files, "unit.mc") == 1);
    list = ast_node_list_new(&context);
    CHECK(list != NULL && list->head == NULL && list->tail == NULL && list->count == 0);
    integer = ast_make_integer_expr(&context, "0xffffffff", AST_INTEGER_HEXADECIMAL, UINT32_MAX, false, test_span);
    CHECK(integer != NULL && integer->lexeme.magnitude == UINT32_MAX);
    CHECK(ast_make_param_decl(&context, AST_TYPE_INT, "a", AST_PARAM_ARRAY, integer, test_span) != NULL);
    CHECK(ast_make_param_decl(&context, AST_TYPE_CHAR, "p", AST_PARAM_SCALAR, NULL, test_span) != NULL);
    CHECK(ast_make_return_stmt(&context, NULL, test_span)->expression == NULL);
    statement = ast_make_empty_stmt(&context, test_span);
    CHECK(statement != NULL);
    CHECK(ast_make_if_stmt(&context, (AstNode *)integer, statement, NULL, test_span)->else_branch == NULL);
    for (index = 0; index < 10000; index++) CHECK(ast_node_list_append(&context, list, statement));
    CHECK(list->count == 10000 && list->tail->next == NULL);
    unit = ast_make_translation_unit(&context, list, test_span);
    CHECK(unit != NULL && context.root == NULL);
    context.root = (AstNode *)unit;
    ast_discard_node(&context, context.root);
    ast_discard_list(&context, list);
    CHECK(context.root == (AstNode *)unit && list->count == 10000);
    joined = source_span_join(test_span, (SourceSpan){1, {2, 1}, {2, 8}});
    CHECK(joined.file == 1 && joined.begin.line == 1 && joined.end.line == 2 && joined.end.column == 8);
    CHECK(!ast_node_list_append(&context, list, NULL) && context.failed);
    CHECK(ast_make_empty_stmt(&context, test_span) == NULL);
    ast_context_destroy(&context);
    CHECK(ast_context_init(&context, 0));
    CHECK(ast_make_unary_expr(&context, (AstUnaryOp)-1, NULL, test_span) == NULL && context.failed);
    CHECK(ast_node_kind_name((AstNodeKind)-1) == NULL);
    CHECK(ast_type_spec_name((AstTypeSpec)100) == NULL);
    CHECK(ast_unary_op_name((AstUnaryOp)100) == NULL);
    CHECK(ast_binary_op_name((AstBinaryOp)-1) == NULL);
    ast_context_destroy(&context);
    return true;
}

typedef struct Coverage { uint64_t kinds; size_t count; } Coverage;
static bool record_kind(const AstWalkEntry *entry, size_t id, void *user)
{
    Coverage *coverage = user;
    (void)id;
    coverage->kinds |= UINT64_C(1) << (unsigned)entry->node->kind;
    coverage->count++;
    return true;
}

static bool test_all_node_kinds(void)
{
    static const char source[] =
        "int g; char data[4]; short f(char p, int a[8]);"
        "short f(char p, int a[2]) { int x; x=1; while(x) {"
        "if(x>2) { --x; continue; } else break; } return p; }"
        "void helper(void) { return; }"
        "void main(void) { int x; int a[4]; ; x=f(1,a); a[x]=+(-(~(!x)));"
        "++x; x=a[0]+2*3-4/2%2; if(x && $KEY_STATUS || x) $0x1000=x;"
        "else $x=0xffff; helper(); return; }";
    AstContext context;
    Coverage coverage = {0};
    AstTranslationUnit *unit;
    CHECK(ast_context_init(&context, 128));
    CHECK(parse_text(&context, source, "all-nodes.mc") == MINIC_PARSE_OK);
    unit = (AstTranslationUnit *)context.root;
    CHECK(unit->base.kind == AST_TRANSLATION_UNIT && unit->declarations->count == 6);
    CHECK(item_at(unit->declarations, 2)->kind == AST_FUNCTION_DECL);
    CHECK(item_at(unit->declarations, 3)->kind == AST_FUNCTION_DEF);
    CHECK(ast_walk(context.root, record_kind, &coverage));
    CHECK(coverage.kinds == ((UINT64_C(1) << (AST_MMIO_LOCATION + 1)) - 1));
    CHECK(coverage.count > 80);
    CHECK(strcmp(source_file_name(&context.source_files, context.root->span.file), "all-nodes.mc") == 0);
    ast_context_destroy(&context);
    return true;
}

static bool test_precedence_and_associativity(void)
{
    AstContext context;
    AstAssignStmt *assignment;
    AstBinaryExpr *expression;
    AstBinaryExpr *left;
    CHECK(ast_context_init(&context, 0));
    CHECK(parse_text(&context, "void main(void){x=1+2*3<<1==7&&a||b;}", "precedence.mc") == MINIC_PARSE_OK);
    assignment = (AstAssignStmt *)item_at(main_body(&context)->statements, 0);
    expression = (AstBinaryExpr *)assignment->value;
    CHECK(expression->base.kind == AST_BINARY_EXPR && expression->operation == AST_BINARY_LOGICAL_OR);
    left = (AstBinaryExpr *)expression->left;
    CHECK(left->operation == AST_BINARY_LOGICAL_AND);
    left = (AstBinaryExpr *)left->left;
    CHECK(left->operation == AST_BINARY_EQ);
    left = (AstBinaryExpr *)left->left;
    CHECK(left->operation == AST_BINARY_SHIFT_LEFT);
    left = (AstBinaryExpr *)left->left;
    CHECK(left->operation == AST_BINARY_ADD);
    CHECK(((AstBinaryExpr *)left->right)->operation == AST_BINARY_MUL);
    CHECK(parse_text(&context, "void main(void){x=10-3-2;}", "association.mc") == MINIC_PARSE_OK);
    expression = (AstBinaryExpr *)((AstAssignStmt *)item_at(main_body(&context)->statements, 0))->value;
    CHECK(expression->operation == AST_BINARY_SUB && expression->left->kind == AST_BINARY_EXPR);
    CHECK(((AstBinaryExpr *)expression->left)->operation == AST_BINARY_SUB);
    CHECK(parse_text(&context, "void main(void){if(a)if(b)x=1;else x=2;}", "else.mc") == MINIC_PARSE_OK);
    {
        AstIfStmt *outer = (AstIfStmt *)item_at(main_body(&context)->statements, 0);
        AstIfStmt *inner = (AstIfStmt *)outer->then_branch;
        CHECK(outer->else_branch == NULL && inner->base.kind == AST_IF_STMT && inner->else_branch != NULL);
    }
    ast_context_destroy(&context);
    return true;
}

static bool test_all_operators(void)
{
    static const char *const binary[] = {"+", "-", "*", "/", "%", "<<", ">>", ">>>", "<", ">", "<=", ">=", "==", "!=", "&", "^", "|", "&&", "||"};
    static const char *const unary[] = {"+", "-", "!", "~", "++", "--"};
    AstContext context;
    size_t index;
    CHECK(ast_context_init(&context, 0));
    for (index = 0; index < sizeof(binary) / sizeof(binary[0]); index++) {
        char source[100];
        AstBinaryExpr *node;
        snprintf(source, sizeof(source), "void main(void){x=a %s b;}", binary[index]);
        CHECK(parse_text(&context, source, "operator.mc") == MINIC_PARSE_OK);
        node = (AstBinaryExpr *)((AstAssignStmt *)item_at(main_body(&context)->statements, 0))->value;
        CHECK(node->base.kind == AST_BINARY_EXPR && (size_t)node->operation == index);
    }
    for (index = 0; index < sizeof(unary) / sizeof(unary[0]); index++) {
        char source[100];
        AstUnaryExpr *node;
        snprintf(source, sizeof(source), "void main(void){x=%s a;}", unary[index]);
        CHECK(parse_text(&context, source, "unary.mc") == MINIC_PARSE_OK);
        node = (AstUnaryExpr *)((AstAssignStmt *)item_at(main_body(&context)->statements, 0))->value;
        CHECK(node->base.kind == AST_UNARY_EXPR && (size_t)node->operation == index);
    }
    ast_context_destroy(&context);
    return true;
}

static bool test_literals_parentheses_and_locations(void)
{
    AstContext context;
    AstCompoundStmt *body;
    AstUnaryExpr *direct;
    AstUnaryExpr *parenthesized;
    AstIntegerExpr *overflow;
    CHECK(ast_context_init(&context, 0));
    CHECK(parse_text(&context, "void main(void)\r\n{\n x=-2147483648; x=-(2147483648); x=18446744073709551616;\n}", "literal.mc") == MINIC_PARSE_OK);
    body = main_body(&context);
    direct = (AstUnaryExpr *)((AstAssignStmt *)item_at(body->statements, 0))->value;
    parenthesized = (AstUnaryExpr *)((AstAssignStmt *)item_at(body->statements, 1))->value;
    overflow = (AstIntegerExpr *)((AstAssignStmt *)item_at(body->statements, 2))->value;
    CHECK(direct->operand->kind == AST_INTEGER_EXPR);
    CHECK(((AstIntegerExpr *)direct->operand)->lexeme.magnitude == UINT64_C(2147483648));
    CHECK(parenthesized->operand->kind == AST_PAREN_EXPR);
    CHECK(overflow->lexeme.magnitude_overflow && strcmp(overflow->lexeme.text, "18446744073709551616") == 0);
    CHECK(context.root->span.begin.line == 1 && context.root->span.end.line == 4);
    CHECK(body->base.span.begin.line == 2 && body->base.span.end.column == 2);
    CHECK(direct->base.span.begin.line == 3 && direct->base.span.begin.column == 4);
    ast_context_destroy(&context);
    return true;
}

static bool test_mmio_and_assignment_shape(void)
{
    AstContext context;
    AstNodeList *statements;
    AstAssignStmt *assignment;
    AstMmioReadExpr *read;
    AstMmioLocation *location;
    CHECK(ast_context_init(&context, 0));
    CHECK(parse_text(&context, "void main(void){a[f()]=g(); x=$address; $0x1000=x;}", "effects.mc") == MINIC_PARSE_OK);
    statements = main_body(&context)->statements;
    assignment = (AstAssignStmt *)item_at(statements, 0);
    CHECK(assignment->target->kind == AST_ARRAY_SUBSCRIPT_EXPR && assignment->value->kind == AST_CALL_EXPR);
    CHECK(((AstArraySubscriptExpr *)assignment->target)->index->kind == AST_CALL_EXPR);
    read = (AstMmioReadExpr *)((AstAssignStmt *)item_at(statements, 1))->value;
    CHECK(read->base.kind == AST_MMIO_READ_EXPR && read->address->address_kind == AST_MMIO_NAME_ADDRESS);
    CHECK(strcmp(read->address->value.name, "address") == 0);
    location = (AstMmioLocation *)((AstAssignStmt *)item_at(statements, 2))->target;
    CHECK(location->base.kind == AST_MMIO_LOCATION && location->address->address_kind == AST_MMIO_INTEGER_ADDRESS);
    CHECK(location->address->value.integer->lexeme.magnitude == 4096);
    ast_context_destroy(&context);
    return true;
}

static bool test_syntax_rejection_and_root_reset(void)
{
    static const char *const invalid[] = {
        "", "void main(){}", "void main(void){int x=1;}",
        "void main(void){int a,b;}", "void main(void){x=1;int y;}",
        "void main(void){{int x;}}", "int a[2][3];", "int a[];",
        "void main(void){for(;;);}", "void main(void){a=b=1;}",
        "void main(void){a++;}", "void main(void){x=$(a+1);}",
        "void main(void){x=$f();}", "void main(void){x=$a[0];}",
        "void main(void){x=012;}", "void main(void){@;}",
        "void main(void){/* open", "void main(void){return;", "/* only"
    };
    AstContext context;
    size_t index;
    CHECK(ast_context_init(&context, 0));
    for (index = 0; index < sizeof(invalid) / sizeof(invalid[0]); index++) {
        CHECK(parse_text(&context, "void main(void){}", "valid.mc") == MINIC_PARSE_OK);
        CHECK(context.root != NULL);
        CHECK(parse_text(&context, invalid[index], "invalid.mc") == MINIC_PARSE_ERROR);
        CHECK(context.root == NULL && !context.failed);
    }
    /* 这些是静态语义错误，不应混入 parser/AST 的语法判定。 */
    CHECK(parse_text(&context, "int a[0]; int f(void){break;return unknown;}", "semantic-later.mc") == MINIC_PARSE_OK);
    ast_context_destroy(&context);
    return true;
}

static bool test_resource_failure(void)
{
    AstContext context;
    CHECK(ast_context_init(&context, SIZE_MAX));
    CHECK(parse_text(&context, "void main(void){}", "resource.mc") == MINIC_PARSE_RESOURCE_ERROR);
    CHECK(context.root == NULL && context.failed);
    ast_context_destroy(&context);
    CHECK(ast_context_init(&context, 0));
    CHECK(minic_parse_stream(&context, NULL, NULL) == MINIC_PARSE_ERROR && context.root == NULL);
    CHECK(minic_parse_stream(NULL, NULL, NULL) == MINIC_PARSE_ERROR);
    ast_context_destroy(&context);
    return true;
}

static bool test_deterministic_output_and_escaping(void)
{
    AstContext first;
    AstContext second;
    FILE *a = tmpfile();
    FILE *b = tmpfile();
    FILE *dot;
    char *left;
    char *right;
    const char *name = "quoted\"\\path\nfile.mc";
    CHECK(a != NULL && b != NULL);
    CHECK(ast_context_init(&first, 32) && ast_context_init(&second, 4096));
    CHECK(parse_text(&first, "void main(void){return;}", name) == MINIC_PARSE_OK);
    CHECK(parse_text(&second, "void main(void){return;}", name) == MINIC_PARSE_OK);
    CHECK(ast_print(a, &first, first.root) && ast_print(b, &second, second.root));
    left = read_stream(a); right = read_stream(b);
    CHECK(left != NULL && right != NULL && strcmp(left, right) == 0);
    CHECK(strstr(left, "root: TranslationUnit") != NULL && strstr(left, "ReturnStmt") != NULL);
    free(left); free(right); fclose(a); fclose(b);
    a = tmpfile(); b = tmpfile();
    CHECK(a != NULL && b != NULL);
    CHECK(ast_dot_print(a, &first, first.root) && ast_dot_print(b, &second, second.root));
    left = read_stream(a); right = read_stream(b);
    CHECK(left != NULL && right != NULL && strcmp(left, right) == 0);
    CHECK(strstr(left, "quoted\\\"\\\\path\\nfile.mc") != NULL);
    dot = fopen("build/ast_tests/escaping.dot", "wb");
    CHECK(dot != NULL && fputs(left, dot) != EOF && fclose(dot) == 0);
    free(left); free(right); fclose(a); fclose(b);
    CHECK(!ast_print(NULL, &first, first.root));
    CHECK(!ast_dot_print(stdout, &first, NULL));
    ast_context_destroy(&first); ast_context_destroy(&second);
    return true;
}

static bool test_deep_and_wide_trees(void)
{
    const size_t terms = 12000;
    const char *prefix = "void main(void){x=";
    const size_t prefix_length = strlen(prefix);
    char *source = malloc(prefix_length + terms * 2 + 10);
    AstContext context;
    Coverage coverage = {0};
    FILE *output;
    size_t index;
    CHECK(source != NULL && ast_context_init(&context, 0));
    memcpy(source, prefix, prefix_length);
    for (index = 0; index < terms; index++) memcpy(source + prefix_length + index * 2, "1+", 2);
    strcpy(source + prefix_length + terms * 2, "1;}");
    CHECK(parse_text(&context, source, "deep.mc") == MINIC_PARSE_OK);
    CHECK(ast_walk(context.root, record_kind, &coverage) && coverage.count > terms * 2);
    output = tmpfile();
    CHECK(output != NULL && ast_print(output, &context, context.root) && fflush(output) == 0);
    fclose(output);
    output = tmpfile();
    CHECK(output != NULL && ast_dot_print(output, &context, context.root) && fflush(output) == 0);
    fclose(output);
    strcpy(source, "void main(void){");
    memset(source + strlen("void main(void){"), ';', terms);
    strcpy(source + strlen("void main(void){") + terms, "}");
    CHECK(parse_text(&context, source, "wide.mc") == MINIC_PARSE_OK);
    CHECK(main_body(&context)->statements->count == terms);
    output = tmpfile();
    CHECK(output != NULL && ast_dot_print(output, &context, context.root) && fflush(output) == 0);
    fclose(output);
    free(source); ast_context_destroy(&context);
    return true;
}

static bool test_example_and_graphviz_artifact(void)
{
    AstContext context;
    FILE *input = fopen("examples/ast_demo.mc", "rb");
    FILE *output;
    CHECK(input != NULL && ast_context_init(&context, 0));
    CHECK(minic_parse_stream(&context, input, "examples/ast_demo.mc") == MINIC_PARSE_OK);
    fclose(input);
    output = fopen("build/ast_tests/ast_demo.dot", "wb");
    CHECK(output != NULL && ast_dot_print(output, &context, context.root) && fclose(output) == 0);
    output = fopen("build/ast_tests/ast_demo.ast.txt", "wb");
    CHECK(output != NULL && ast_print(output, &context, context.root) && fclose(output) == 0);
    ast_context_destroy(&context);
    return true;
}

int main(void)
{
    static const struct Test { const char *name; bool (*run)(void); } tests[] = {
        {"node list, constructors and lifetime", test_node_list_and_constructors},
        {"all node kinds through real parser", test_all_node_kinds},
        {"precedence, associativity and dangling else", test_precedence_and_associativity},
        {"all unary and binary operators", test_all_operators},
        {"literal preservation, parentheses and locations", test_literals_parentheses_and_locations},
        {"MMIO and assignment structure", test_mmio_and_assignment_shape},
        {"syntax rejection and root reset", test_syntax_rejection_and_root_reset},
        {"resource failure", test_resource_failure},
        {"deterministic output and DOT escaping", test_deterministic_output_and_escaping},
        {"deep and wide trees", test_deep_and_wide_trees},
        {"example and Graphviz artifact", test_example_and_graphviz_artifact}
    };
    size_t index;
    for (index = 0; index < sizeof(tests) / sizeof(tests[0]); index++) {
        if (!tests[index].run()) { fprintf(stderr, "FAIL: %s\n", tests[index].name); return EXIT_FAILURE; }
        printf("PASS: %s\n", tests[index].name);
    }
    printf("All %zu AST tests passed.\n", sizeof(tests) / sizeof(tests[0]));
    return EXIT_SUCCESS;
}
