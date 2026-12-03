// mem.c
#define _DEFAULT_SOURCE

#include <assert.h>
#include <stddef.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <sys/mman.h>
#include <unistd.h>

#include "mem.h"

#include "mem_internals.h"
clear
#include "util.h"

void debug_block(struct block_header* b, const char* fmt, ... );
void debug(const char* fmt, ... );

extern inline block_size size_from_capacity( block_capacity cap );
extern inline block_capacity capacity_from_size( block_size sz );

static bool            block_is_big_enough( size_t query, struct block_header* block ) { return block->capacity.bytes >= query; }
static size_t          pages_count   ( size_t mem )                      { return mem / getpagesize() + ((mem % getpagesize()) > 0); }
static size_t          round_pages   ( size_t mem )                      { return getpagesize() * pages_count( mem ) ; }

static void block_init( void* restrict addr, block_size block_sz, void* restrict next ) {
  *((struct block_header*)addr) = (struct block_header) {
    .next = next,
    .capacity = capacity_from_size(block_sz),
    .is_free = true
  };
}

static size_t region_actual_size( size_t query ) { return size_max( round_pages( query ), REGION_MIN_SIZE ); }

extern inline bool region_is_invalid( const struct region* r );



static void* map_pages(void const* addr, size_t length, int additional_flags) {
  return mmap( (void*) addr, length, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS | additional_flags , -1, 0 );
}

/*  аллоцировать регион памяти и инициализировать его блоком */
static struct region alloc_region  ( void const * addr, size_t query ) {
  const block_size min_size = size_from_capacity( (block_capacity) { .bytes = query } );
  const size_t size = region_actual_size( min_size.bytes );

  /* Try to map exactly at `addr` first; if it is taken, let the kernel pick a place near it. */
  void* mapped = map_pages( addr, size, MAP_FIXED_NOREPLACE );
  if ( mapped == MAP_FAILED ) mapped = map_pages( addr, size, 0 );
  if ( mapped == MAP_FAILED ) return REGION_INVALID;

  block_init( mapped, (block_size) { .bytes = size }, NULL );
  return (struct region) { .addr = mapped, .size = size, .extends = ( mapped == addr ) };
}

static void* block_after( struct block_header const* block )         ;
static bool blocks_continuous( struct block_header const* fst, struct block_header const* snd );

void* heap_init( size_t initial ) {
  const struct region region = alloc_region( HEAP_START, initial );
  if ( region_is_invalid(&region) ) return NULL;

  return region.addr;
}

/*  освободить регион, начинающийся с блока `first`; вернуть первый блок следующего региона */
static struct block_header* unmap_region( struct block_header* first ) {
  struct block_header* last = first;
  while ( last->next != NULL && blocks_continuous( last, last->next ) ) last = last->next;

  /* `next` has to be read before munmap: the headers disappear together with the region. */
  struct block_header* const next_region = last->next;
  const size_t region_size = (size_t) ( (uint8_t*) block_after( last ) - (uint8_t*) first );
  munmap( first, region_size );
  return next_region;
}

/*  освободить всю память, выделенную под кучу */
void heap_term( ) {
  struct block_header* region = (struct block_header*) HEAP_START;
  while ( region != NULL ) region = unmap_region( region );
}

/* Every capacity is a multiple of BLOCK_ALIGN, otherwise the next header would be misaligned;
   that is why the minimum is 32 and not 24. */
#define BLOCK_MIN_CAPACITY 32

/*  --- Разделение блоков (если найденный свободный блок слишком большой )--- */

static bool block_splittable( struct block_header* restrict block, size_t query) {
  return block-> is_free && query + offsetof( struct block_header, contents ) + BLOCK_MIN_CAPACITY <= block->capacity.bytes;
}

static bool split_if_too_big( struct block_header* block, size_t query ) {
  if ( !block_splittable( block, query ) ) return false;

  /* The rest starts right after the first `query` bytes of contents and keeps the old `next`. */
  const block_size rest_size = { .bytes = block->capacity.bytes - query };
  struct block_header* const rest = (struct block_header*) ( block->contents + query );
  block_init( rest, rest_size, block->next );

  block->capacity.bytes = query;
  block->next = rest;
  return true;
}


/*  --- Слияние соседних свободных блоков --- */

static void* block_after( struct block_header const* block )              {
  return  (void*) (block->contents + block->capacity.bytes);
}
static bool blocks_continuous (
                               struct block_header const* fst,
                               struct block_header const* snd ) {
  return (void*)snd == block_after(fst);
}

static bool mergeable(struct block_header const* restrict fst, struct block_header const* restrict snd) {
  return fst->is_free && snd->is_free && blocks_continuous( fst, snd ) ;
}

static bool try_merge_with_next( struct block_header* block ) {
  struct block_header* const next = block->next;
  if ( next == NULL || !mergeable( block, next ) ) return false;

  block->capacity.bytes += size_from_capacity( next->capacity ).bytes;
  block->next = next->next;
  return true;
}

static void merge_with_all_next( struct block_header* block ) {
  while ( try_merge_with_next( block ) ) { /* keep absorbing the free blocks that follow */ }
}


/*  --- ... ecли размера кучи хватает --- */

struct block_search_result {
  enum {BSR_FOUND_GOOD_BLOCK, BSR_REACHED_END_NOT_FOUND, BSR_CORRUPTED} type;
  struct block_header* block;
};


static struct block_search_result find_good_or_last  ( struct block_header* restrict block, size_t sz )    {
  if ( block == NULL ) return (struct block_search_result) { .type = BSR_CORRUPTED, .block = NULL };

  struct block_header* last = block;
  for ( struct block_header* current = block; current != NULL; current = current->next ) {
    merge_with_all_next( current );
    if ( current->is_free && block_is_big_enough( sz, current ) )
      return (struct block_search_result) { .type = BSR_FOUND_GOOD_BLOCK, .block = current };
    last = current;
  }
  return (struct block_search_result) { .type = BSR_REACHED_END_NOT_FOUND, .block = last };
}

/*  Попробовать выделить память в куче начиная с блока `block` не пытаясь расширить кучу
 Можно переиспользовать как только кучу расширили. */
static struct block_search_result try_memalloc_existing ( size_t query, struct block_header* block ) {
  const struct block_search_result result = find_good_or_last( block, query );
  if ( result.type == BSR_FOUND_GOOD_BLOCK ) {
    split_if_too_big( result.block, query );
    result.block->is_free = false;
  }
  return result;
}



/*  Расширить кучу новым регионом после блока `last`.
 Вернуть блок, с которого нужно продолжить поиск, или NULL, если память получить не удалось. */
static struct block_header* grow_heap( struct block_header* restrict last, size_t query ) {
  const struct region region = alloc_region( block_after( last ), query );
  if ( region_is_invalid( &region ) ) return NULL;

  struct block_header* const new_block = region.addr;
  last->next = new_block;

  /* A region placed right after `last` can be glued to it, but only if `last` is free. */
  if ( region.extends && try_merge_with_next( last ) ) return last;
  return new_block;
}

/* Bigger requests can never be served and would overflow the size arithmetic below. */
#define BLOCK_MAX_QUERY (SIZE_MAX - REGION_MIN_SIZE)

static size_t align_up( size_t value, size_t alignment ) {
  return ( value + alignment - 1 ) / alignment * alignment;
}

static size_t capacity_for_query( size_t query ) {
  return align_up( size_max( query, BLOCK_MIN_CAPACITY ), BLOCK_ALIGN );
}

/*  Реализует основную логику malloc и возвращает заголовок выделенного блока */
static struct block_header* memalloc( size_t query, struct block_header* heap_start) {
  if ( query > BLOCK_MAX_QUERY ) return NULL;
  const size_t capacity = capacity_for_query( query );

  struct block_search_result result = try_memalloc_existing( capacity, heap_start );
  if ( result.type == BSR_REACHED_END_NOT_FOUND ) {
    struct block_header* const grown = grow_heap( result.block, capacity );
    if ( grown == NULL ) return NULL;
    result = try_memalloc_existing( capacity, grown );
  }

  return result.type == BSR_FOUND_GOOD_BLOCK ? result.block : NULL;
}

void* _malloc( size_t query ) {
  struct block_header* const addr = memalloc( query, (struct block_header*) HEAP_START );
  if (addr) return addr->contents;
  else return NULL;
}

static struct block_header* block_get_header(void* contents) {
  return (struct block_header*) (((uint8_t*)contents)-offsetof(struct block_header, contents));
}

void _free( void* mem ) {
  if (!mem) return ;
  struct block_header* header = block_get_header( mem );
  header->is_free = true;
  merge_with_all_next( header );
}