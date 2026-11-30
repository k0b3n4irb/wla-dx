
#include <ctype.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

#include "defines.h"
#include "discard.h"
#include "files.h"
#include "write.h"
#include "analyze.h"
#include "main.h"


extern struct reference *g_reference_first, *g_reference_last;
extern struct section *g_sec_first, *g_sec_last;
extern struct section *g_sec_bankhd_first;
extern struct label *g_labels_first, *g_labels_last;
extern struct stack *g_stacks_first, *g_stacks_last;

extern int g_verbose_level;


int discard_unused_sections(void) {

  struct section *s;
  int num_dropped_before = 0, num_dropped_after = -1;
  
  /* iterate section discarding until there's no change in the amount of dropped sections */
  while (num_dropped_before != num_dropped_after) {
    s = g_sec_first;
    while (s != NULL) {
      s->referenced = 0;
      s = s->next;
    }

    num_dropped_before = num_dropped_after;
    discard_iteration();

    num_dropped_after = 0;
    s = g_sec_first;
    while (s != NULL) {
      if (s->referenced == 0)
        s->alive = NO;
      else
        s->alive = YES;
      if (s->alive == NO)
        num_dropped_after++;
      s = s->next;
    }
  }

  if (g_verbose_level >= 1) {
    /* announce all the unreferenced sections that will get dropped */
    s = g_sec_first;
    while (s != NULL) {
      /* skip .SECTIONs that have been appended to other .SECTIONs */
      if (s->alive == NO && s->appended_to == NO)
        print_text(NO, "DISCARD: %s: %s: Section \"%s\" (%d bytes) was discarded.\n",
                get_file_name(s->file_id), get_source_file_name(s->file_id, s->file_id_source), s->name, s->size);
      s = s->next;
    }
  }
  
  return SUCCEEDED;
}


/* the label a reference or a calculation keeps alive: "_sizeof_label" (wlalink makes those
   definitions after the discard, from the label's address) and ":label" (its bank number) keep the
   section of "label". NULL for a name that keeps nothing: a local label (_name, which another
   section cannot reach) or an anonymous one */
static char *_discard_label_name(char *name) {

  if (strncmp(name, "_sizeof_", 8) == 0)
    name += 8;
  else if (name[0] == ':')
    name++;
  if (name[0] == '_' || name[0] == 0 || is_label_anonymous(name) == YES)
    return NULL;

  return name;
}


int discard_iteration(void) {

  struct reference *r;
  struct stack_item *si;
  struct section *s, *ss;
  struct label *l;
  struct stack *st;
  char *name;
  int i;
  
  /* check section names for special characters '!', and check if the section is of proper type.
     every status whose address the linker chooses can be discarded; the ones it does not choose
     (FORCE, OVERWRITE, HEADER, ABSOLUTE, RAM_FORCE) are always kept. SEMISUPERFREE was missing
     from this list, so such a section was kept whether anything referred to it or not */
  s = g_sec_first;
  while (s != NULL) {
    if (s->keep == YES || s->name[0] == '!' || !(s->status == SECTION_STATUS_FREE || s->status == SECTION_STATUS_SEMIFREE || s->status == SECTION_STATUS_SEMISUBFREE || s->status == SECTION_STATUS_SUPERFREE || s->status == SECTION_STATUS_SEMISUPERFREE || s->status == SECTION_STATUS_RAM_FREE || s->status == SECTION_STATUS_RAM_SEMIFREE || s->status == SECTION_STATUS_RAM_SEMISUBFREE)) {
      s->referenced++;
      s->alive = YES;
    }
    s = s->next;
  }

  /* loop through references */
  r = g_reference_first;
  while (r != NULL) {
    /* references to local labels don't count; _sizeof_label and :label count for label */
    name = _discard_label_name(r->name);
    if (name == NULL) {
      r = r->next;
      continue;
    }

    if (r->section_status != 0)
      s = find_section(r->section);
    else
      s = NULL;

    /* OpenSNES: resolved the way write.c resolves it, namespace fallback included, so that a label
       reached through "namespace.label" keeps its section alive */
    find_label_or_namespace_fallback(name, s, &l, NULL);

    if (l != NULL && l->section_status == ON) {
      s = l->section_struct;
      if (s == NULL)
        print_text(NO, "DISCARD_ITERATION: Internal error! Please send a bug report.\n");
      if (r->section_status == OFF)
        s->referenced++;
      else if (r->section != s->id) {
        ss = g_sec_bankhd_first;
        /* find it in special sections first */
        while (ss != NULL && ss->id != r->section)
          ss = ss->next;
        if (ss == NULL)
          ss = find_section(r->section);
        if (ss->alive == YES)
          s->referenced++;
      }
    }
    r = r->next;
  }

  /* loop through computations */
  st = g_stacks_first;
  while (st != NULL) {
    if (st->section_status != 0) {
      /* OpenSNES: a computation of a bank header section: find_section() does not return those
         (it returned NULL here, and "ss->alive" below read through it). bank header sections are
         never discarded */
      ss = g_sec_bankhd_first;
      while (ss != NULL && ss->id != st->section)
        ss = ss->next;
      if (ss == NULL)
        ss = find_section(st->section);
    }
    else
      ss = NULL;

    si = st->stack_items;
    i = 0;
    while (i != st->stacksize) {
      if (si->type == STACK_ITEM_TYPE_LABEL && is_label_anonymous(si->string) == NO) {
        name = si->string;
        if (strncmp(name, "_sizeof_", 8) == 0 && name[8] != '_' && name[8] != 0)
          name += 8;
        find_label_or_namespace_fallback(name, ss, &l, NULL);

        if (l != NULL && l->section_struct != NULL) {
          s = l->section_struct;
          /* OpenSNES: a definition (.DEFINE X label+1) is not part of the bytes of the section it is
             written in: whoever uses X uses the label, whether that section lives or not. it keeps
             the label's section the way a definition at file scope does. counted only when the
             section of the definition was alive, a live user of X got the address of a label whose
             section had been dropped, silently */
          if (st->section_status == OFF || st->position == STACK_POSITION_DEFINITION)
            s->referenced++;
          else if (st->section != s->id) {
            if (ss->alive == YES)
              s->referenced++;
          }
        }
      }
      si++;
      i++;
    }
    st = st->next;
  }


  return SUCCEEDED;
}


/* drop labels that are inside discarded sections */
int discard_dropped_labels(void) {

  struct section *s;
  struct label *l;

  l = g_labels_first;
  while (l != NULL) {
    if (l->section_status == ON) {
      /* find the section */
      s = find_section(l->section);

      /* is it dead? */
      if (s->alive == NO) {
        /* don't actually free the label from memory, but mark it dead */
        l->alive = NO;
        l = l->next;
      }
      else
        l = l->next;
    }
    else
      l = l->next;
  }

  return SUCCEEDED;
}
