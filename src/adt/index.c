/**
 * @implements index.h
 */

/* set log level for prints in this file */
#define LOG_LEVEL LOG_LEVEL_DEBUG

#include <stdlib.h>
#include <stdio.h>
#include <string.h>
#include <limits.h> // for LINE_MAX

// Define LINE_MAX if it's not defined
#ifndef LINE_MAX
#define LINE_MAX 2048  // Default value
#endif

#include "printing.h"
#include "index.h"
#include "defs.h"
#include "common.h"
#include "list.h"
#include "map.h"
#include "set.h"


struct index {
    map_t *terms;
    set_t *all_doc_names;
    size_t doc_count;
    size_t term_count;
};

/**
 * You may utilize this for lists of query results, or write your own comparison function.
 */
ATTR_MAYBE_UNUSED
int compare_results_by_score(query_result_t *a, query_result_t *b) {
    if (a->score > b->score) {
        return -1;
    }
    if (a->score < b->score) {
        return 1;
    }
    return 0;
}

/**
 * @brief debug / helper to print a list of strings with a description.
 * Can safely be removed, but could be useful for debugging/development.
 *
 * Remove this function from your finished program once you are done
 */
ATTR_MAYBE_UNUSED
static void print_list_of_strings(const char *descr, list_t *tokens) {
    if (LOG_LEVEL <= LOG_LEVEL_INFO) {
        return;
    }
    list_iter_t *tokens_iter = list_createiter(tokens);
    if (!tokens_iter) {
        /* this is not a critical function, so just print an error and return. */
        pr_error("Failed to create iterator\n");
        return;
    }

    pr_info("\n%s:", descr);
    while (list_hasnext(tokens_iter)) {
        char *token = (char *) list_next(tokens_iter);
        pr_info("\"%s\", ", token);
    }
    pr_info("\n");

    list_destroyiter(tokens_iter);
}

index_t *index_create() {
    index_t *index = malloc(sizeof(index_t));
    if (index == NULL) {
        pr_error("Failed to allocate memory for index\n");
        return NULL;
    }

    // Initialize the map of terms to documents
    index->terms = map_create((cmp_fn)strcmp, hash_string_fnv1a64);
    if (index->terms == NULL) {
        pr_error("Failed to create terms map\n");
        free(index);
        return NULL;
    }

    // Initialize the set of document names
    index->all_doc_names = set_create((cmp_fn)strcmp);
    if (index->all_doc_names == NULL) {
        pr_error("Failed to create document names set\n");
        map_destroy(index->terms, NULL, NULL);
        free(index);
        return NULL;
    }

    // Initialize counters
    index->doc_count = 0;
    index->term_count = 0;

    return index;
}

void index_destroy(index_t *index) {
    if (index == NULL) {
        return;
    }

    // Free the map of terms to documents
    // For each term, we need to free:
    // 1. The document list for each term
    // 2. The term string itself
    if (index->terms != NULL) {
        map_iter_t *term_iter = map_createiter(index->terms);
        if (term_iter != NULL) {
            while (map_hasnext(term_iter)) {
                entry_t *entry = map_next(term_iter);
                // Free the set of documents for this term
                set_destroy((set_t *)entry->val, NULL);
            }
            map_destroyiter(term_iter);
        }
        // Free the term map itself, freeing each term string (key) but not freeing values
        // as we've already freed them above
        map_destroy(index->terms, free, NULL);
    }

    // Free the set of document names
    // The document names are owned by the index and need to be freed
    if (index->all_doc_names != NULL) {
        set_destroy(index->all_doc_names, free);
    }

    // Finally free the index itself
    free(index);
}

int index_document(index_t *index, char *doc_name, list_t *terms) {
    if (!index || !doc_name || !terms) {
        pr_error("Invalid arguments to index_document\n");
        return -1;
    }

    // Add the document name to our set of all documents
    char *doc_name_copy = strdup(doc_name);
    if (!doc_name_copy) {
        pr_error("Failed to duplicate document name\n");
        return -1;
    }
    
    char *old_doc = set_insert(index->all_doc_names, doc_name_copy);
    if (old_doc) {
        // Document was already in the set, free our copy
        free(doc_name_copy);
        doc_name_copy = old_doc;
    } else {
        // Document is new, increment counter
        index->doc_count++;
    }

    // Process each term in the document
    list_iter_t *term_iter = list_createiter(terms);
    if (!term_iter) {
        pr_error("Failed to create term iterator\n");
        return -1;
    }

    while (list_hasnext(term_iter)) {
        char *term = (char *)list_next(term_iter);
        
        // Get or create the set of documents for this term
        entry_t *term_entry = map_get(index->terms, term);
        set_t *doc_set;
        
        if (term_entry == NULL) {
            // This is a new term, create a set for its documents
            char *term_copy = strdup(term);
            if (!term_copy) {
                pr_error("Failed to duplicate term\n");
                list_destroyiter(term_iter);
                return -1;
            }
            
            doc_set = set_create((cmp_fn)strcmp);
            if (!doc_set) {
                pr_error("Failed to create document set\n");
                free(term_copy);
                list_destroyiter(term_iter);
                return -1;
            }
            
            // Insert the new term and its document set into the map
            map_insert(index->terms, term_copy, doc_set);
        } else {
            // Term already exists, get its document set
            doc_set = (set_t *)term_entry->val;
        }
        
        // Add the document to the set for this term
        // We use the same doc_name_copy that's in the all_doc_names set
        set_insert(doc_set, doc_name_copy);
        
        // Increment the term counter
        index->term_count++;
    }
    
    list_destroyiter(term_iter);
    
    // The terms list is now owned by the index, so we don't free it
    // The document name is now owned by the index, so we don't free it
    
    return 0;
}

/**
 * Parser structure for recursive descent parsing of the query grammar:
 * 
 * query   ::= andterm | andterm "&!" query
 * andterm ::= orterm | orterm "&&" andterm
 * orterm  ::= term | term "||" orterm
 * term    ::= "(" query ")" | word
 * word    ::= <alphanumeric string>
 */
typedef struct parser {
    list_t *tokens;
    list_iter_t *iter;
    char *current;
    char *lookahead;
    char errbuf[LINE_MAX];
} parser_t;

/**
 * Initialize the parser with the query tokens
 */
static int parser_init(parser_t *parser, list_t *query_tokens) {
    if (!parser || !query_tokens) {
        return -1;
    }
    
    parser->tokens = query_tokens;
    parser->iter = list_createiter(query_tokens);
    if (!parser->iter) {
        return -1;
    }
    
    parser->current = NULL;
    parser->lookahead = NULL;
    parser->errbuf[0] = '\0';
    
    // Initialize by advancing to the first token
    if (list_hasnext(parser->iter)) {
        parser->current = (char *)list_next(parser->iter);
        if (list_hasnext(parser->iter)) {
            parser->lookahead = (char *)list_next(parser->iter);
        }
    }
    
    return 0;
}

/**
 * Advance to the next token
 */
static void parser_advance(parser_t *parser) {
    parser->current = parser->lookahead;
    parser->lookahead = list_hasnext(parser->iter) ? (char *)list_next(parser->iter) : NULL;
}

/**
 * Check if the current token matches the expected string
 */
ATTR_MAYBE_UNUSED
static int parser_match(parser_t *parser, const char *str) {
    if (!parser->current) {
        return 0;
    }
    return strcmp(parser->current, str) == 0;
}

/**
 * Check if a string is a reserved operator
 */
static int is_operator(const char *str) {
    return (strcmp(str, "&&") == 0 || 
            strcmp(str, "||") == 0 || 
            strcmp(str, "&!") == 0 ||
            strcmp(str, "&") == 0 ||
            strcmp(str, "|") == 0 ||
            strcmp(str, "!") == 0 ||
            strcmp(str, "(") == 0 ||
            strcmp(str, ")") == 0);
}

static set_t *parse_query(parser_t *parser, index_t *index);
static set_t *parse_andterm(parser_t *parser, index_t *index);
static set_t *parse_orterm(parser_t *parser, index_t *index);
static set_t *parse_term(parser_t *parser, index_t *index);
static set_t *parse_word(parser_t *parser, index_t *index);

/**
 * Parse a query: query ::= andterm | andterm "&!" query
 */
static set_t *parse_query(parser_t *parser, index_t *index) {
    if (!parser->current) {
        snprintf(parser->errbuf, LINE_MAX, "Unexpected end of query");
        return NULL;
    }
    
    set_t *left = parse_andterm(parser, index);
    if (!left) {
        return NULL;
    }
    
    if (parser->current && strcmp(parser->current, "&!") == 0) {
        parser_advance(parser);
        set_t *right = parse_query(parser, index);
        if (!right) {
            set_destroy(left, NULL);
            return NULL;
        }
        
        // Perform set difference (NOT operation): left - right
        // First, create a copy of all document names
        set_t *all_docs = set_create((cmp_fn)strcmp);
        if (!all_docs) {
            set_destroy(left, NULL);
            set_destroy(right, NULL);
            snprintf(parser->errbuf, LINE_MAX, "Failed to create document set");
            return NULL;
        }
        
        // Copy all document names to our new set
        set_iter_t *iter = set_createiter(index->all_doc_names);
        if (!iter) {
            set_destroy(all_docs, NULL);
            set_destroy(left, NULL);
            set_destroy(right, NULL);
            snprintf(parser->errbuf, LINE_MAX, "Failed to create iterator");
            return NULL;
        }
        
        while (set_hasnext(iter)) {
            void *doc = set_next(iter);
            set_insert(all_docs, doc);
        }
        set_destroyiter(iter);
        
        // Compute result = left ∩ (all_docs - right)
        set_t *not_right = set_difference(all_docs, right);
        if (!not_right) {
            set_destroy(left, NULL);
            snprintf(parser->errbuf, LINE_MAX, "Failed to compute NOT operation");
            return NULL;
        }
        
        return set_intersection(left, not_right);
    }
    
    return left;
}

/**
 * Parse an AND term: andterm ::= orterm | orterm "&&" andterm
 */
static set_t *parse_andterm(parser_t *parser, index_t *index) {
    if (!parser->current) {
        snprintf(parser->errbuf, LINE_MAX, "Unexpected end of query");
        return NULL;
    }
    
    set_t *left = parse_orterm(parser, index);
    if (!left) {
        return NULL;
    }
    
    // Check for '&&' or a sequence of '&' '&'
    if ((parser->current && strcmp(parser->current, "&&") == 0) || 
        (parser->current && parser->lookahead && 
         strcmp(parser->current, "&") == 0 && strcmp(parser->lookahead, "&") == 0)) {
        
        // Handle both '&&' as a single token or '&' '&' as separate tokens
        if (strcmp(parser->current, "&") == 0) {
            parser_advance(parser);
            parser_advance(parser);
        } else {
            parser_advance(parser);
        }
        
        set_t *right = parse_andterm(parser, index);
        if (!right) {
            set_destroy(left, NULL);
            return NULL;
        }
        
        // Perform set intersection (AND operation)
        return set_intersection(left, right);
    }
    
    return left;
}

/**
 * Parse an OR term: orterm ::= term | term "||" orterm
 */
static set_t *parse_orterm(parser_t *parser, index_t *index) {
    if (!parser->current) {
        snprintf(parser->errbuf, LINE_MAX, "Unexpected end of query");
        return NULL;
    }
    
    set_t *left = parse_term(parser, index);
    if (!left) {
        return NULL;
    }
    
    if (parser->current && strcmp(parser->current, "||") == 0) {
        parser_advance(parser);
        set_t *right = parse_orterm(parser, index);
        if (!right) {
            set_destroy(left, NULL);
            return NULL;
        }
        
        // Perform set union (OR operation)
        return set_union(left, right);
    }
    
    return left;
}

/**
 * Parse a term: term ::= "(" query ")" | word
 */
static set_t *parse_term(parser_t *parser, index_t *index) {
    if (!parser->current) {
        snprintf(parser->errbuf, LINE_MAX, "Unexpected end of query");
        return NULL;
    }
    
    if (strcmp(parser->current, "(") == 0) {
        parser_advance(parser);
        set_t *result = parse_query(parser, index);
        if (!result) {
            return NULL;
        }
        
        if (!parser->current || strcmp(parser->current, ")") != 0) {
            set_destroy(result, NULL);
            snprintf(parser->errbuf, LINE_MAX, "Expected closing parenthesis");
            return NULL;
        }
        
        // Consume the closing parenthesis
        parser_advance(parser);
        return result;
    } else {
        return parse_word(parser, index);
    }
}

/**
 * Parse a word token (terminal)
 */
static set_t *parse_word(parser_t *parser, index_t *index) {
    if (!parser->current) {
        snprintf(parser->errbuf, LINE_MAX, "Unexpected end of query");
        return NULL;
    }
    
    if (is_operator(parser->current)) {
        snprintf(parser->errbuf, LINE_MAX, "Unexpected operator '%s' where a word was expected", 
                 parser->current);
        return NULL;
    }
    
    char *word = parser->current;
    
    // Find the document set for this word
    entry_t *entry = map_get(index->terms, word);
    set_t *doc_set = NULL;
    
    if (entry) {
        // Create a copy of the document set
        doc_set = set_create((cmp_fn)strcmp);
        if (!doc_set) {
            snprintf(parser->errbuf, LINE_MAX, "Failed to create document set");
            return NULL;
        }
        
        set_t *orig_set = (set_t *)entry->val;
        set_iter_t *iter = set_createiter(orig_set);
        if (!iter) {
            set_destroy(doc_set, NULL);
            snprintf(parser->errbuf, LINE_MAX, "Failed to create iterator");
            return NULL;
        }
        
        while (set_hasnext(iter)) {
            void *doc = set_next(iter);
            set_insert(doc_set, doc);
        }
        set_destroyiter(iter);
    } else {
        // Word not found, return empty set
        doc_set = set_create((cmp_fn)strcmp);
        if (!doc_set) {
            snprintf(parser->errbuf, LINE_MAX, "Failed to create document set");
            return NULL;
        }
    }
    
    // Consume the word token
    parser_advance(parser);
    
    return doc_set;
}

/**
 * Convert a set of document names to a list of query results
 */
static list_t *set_to_results(set_t *doc_set, index_t *index, const char *errmsg) {
    (void)index;
    (void)errmsg;

    if (!doc_set) {
        return NULL;
    }
    
    list_t *results = list_create((cmp_fn)compare_results_by_score);
    if (!results) {
        set_destroy(doc_set, NULL);
        return NULL;
    }
    
    set_iter_t *iter = set_createiter(doc_set);
    if (!iter) {
        list_destroy(results, free);
        set_destroy(doc_set, NULL);
        return NULL;
    }
    
    while (set_hasnext(iter)) {
        char *doc_name = (char *)set_next(iter);
        
        // Create result structure
        query_result_t *result = malloc(sizeof(query_result_t));
        if (!result) {
            continue;
        }
        
        result->doc_name = doc_name;
        result->score = 1.0;
        
        // Add to results list
        if (list_addlast(results, result) < 0) {
            free(result);
        }
    }
    
    set_destroyiter(iter);
    set_destroy(doc_set, NULL);
    
    // Sort results by score
    list_sort(results);
    
    return results;
}

list_t *index_query(index_t *index, list_t *query_tokens, char *errmsg) {
    print_list_of_strings("query", query_tokens);

    if (!index || !query_tokens) {
        snprintf(errmsg, LINE_MAX, "Invalid index or query");
        return NULL;
    }

    // Ensure we have at least one query term
    if (list_length(query_tokens) == 0) {
        snprintf(errmsg, LINE_MAX, "Empty query");
        return NULL;
    }
    
    // Initialize the parser
    parser_t parser;
    if (parser_init(&parser, query_tokens) != 0) {
        snprintf(errmsg, LINE_MAX, "Failed to initialize parser");
        return NULL;
    }
    
    // Parse the query using our grammar
    set_t *result_docs = parse_query(&parser, index);
    
    // Check for parser errors
    if (!result_docs) {
        // Copy error from parser to caller's error buffer
        strncpy(errmsg, parser.errbuf, LINE_MAX);
        // Ensure null termination
        errmsg[LINE_MAX - 1] = '\0';
        list_destroyiter(parser.iter);
        return NULL;
    }
    
    // Check for leftover tokens
    if (parser.current != NULL) {
        snprintf(errmsg, LINE_MAX, "Unexpected token '%s' at end of query", parser.current);
        set_destroy(result_docs, NULL);
        list_destroyiter(parser.iter);
        return NULL;
    }
    
    list_destroyiter(parser.iter);
    
    // Convert the set of documents to a list of results
    return set_to_results(result_docs, index, errmsg);
}

void index_stat(index_t *index, size_t *n_docs, size_t *n_terms) {
    if (!index || !n_docs || !n_terms) {
        return;
    }
    
    // Return the number of documents and terms in the index
    *n_docs = index->doc_count;
    *n_terms = index->term_count;
}
