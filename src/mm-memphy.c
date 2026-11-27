/*
 * Copyright (C) 2026 pdnguyen of HCMC University of Technology VNU-HCM
 */

/* Caitoa release
 * Source Code License Grant: The authors hereby grant to Licensee
 * personal permission to use and modify the Licensed Source Code
 * for the sole purpose of studying while attending the course CO2018.
 */

// #ifdef MM_PAGING
/*
 * PAGING based Memory Management
 * Memory physical module mm/mm-memphy.c
 */

#include "mm.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

/*
 *  MEMPHY_mv_csr - move MEMPHY cursor
 *  @mp: memphy struct
 *  @offset: offset
 */
int MEMPHY_mv_csr(struct memphy_struct *mp, addr_t offset)
{
   int numstep = 0;

   mp->cursor = 0;
   while (numstep < offset && numstep < mp->maxsz)
   {
      /* Traverse sequentially */
      mp->cursor = (mp->cursor + 1) % mp->maxsz;
      numstep++;
   }

   return 0;
}

/*
 *  MEMPHY_seq_read - read MEMPHY device
 *  @mp: memphy struct
 *  @addr: address
 *  @value: obtained value
 */
int MEMPHY_seq_read(struct memphy_struct *mp, addr_t addr, BYTE *value)
{
   if (mp == NULL || mp->storage == NULL || value == NULL ||
       mp->maxsz <= 0 || addr >= (addr_t)mp->maxsz)
      return -1;

   if (mp->rdmflg)
      return -1; /* Not compatible mode for sequential read */

   if (MEMPHY_mv_csr(mp, addr)) return -1;
   *value = (BYTE)mp->storage[mp->cursor];

   return 0;
}

/*
 *  MEMPHY_read read MEMPHY device
 *  @mp: memphy struct
 *  @addr: address
 *  @value: obtained value
 */
int MEMPHY_read(struct memphy_struct *mp, addr_t addr, BYTE *value)
{
   if (mp == NULL || value == NULL || mp->storage == NULL ||
       mp->maxsz <= 0 || addr >= (addr_t)mp->maxsz)
      return -1;

   if (mp->rdmflg)
      *value = mp->storage[addr];
   else /* Sequential access device */
      return MEMPHY_seq_read(mp, addr, value);

   return 0;
}

/*
 *  MEMPHY_seq_write - write MEMPHY device
 *  @mp: memphy struct
 *  @addr: address
 *  @data: written data
 */
int MEMPHY_seq_write(struct memphy_struct *mp, addr_t addr, BYTE value)
{

   if (mp == NULL || mp->storage == NULL ||
       mp->maxsz <= 0 || addr >= (addr_t)mp->maxsz)
      return -1;

   if (mp->rdmflg)
      return -1; /* Not compatible mode for sequential read */

   if (MEMPHY_mv_csr(mp, addr)) return -1;
   mp->storage[mp->cursor] = value;

   return 0;
}

/*
 *  MEMPHY_write-write MEMPHY device
 *  @mp: memphy struct
 *  @addr: address
 *  @data: written data
 */
int MEMPHY_write(struct memphy_struct *mp, addr_t addr, BYTE data)
{
   if (mp == NULL || mp->storage == NULL || mp->maxsz <= 0 ||
       addr >= (addr_t)mp->maxsz)
      return -1;

   if (mp->rdmflg)
      mp->storage[addr] = data;
   else /* Sequential access device */
      return MEMPHY_seq_write(mp, addr, data);

   return 0;
}

/*
 *  MEMPHY_format-format MEMPHY device
 *  @mp: memphy struct
 */
int MEMPHY_format(struct memphy_struct *mp, int pagesz)
{
   if (mp == NULL || pagesz <= 0 || mp->maxsz < pagesz)
      return -1;
   struct framephy_struct *head = NULL;
   struct framephy_struct **tail = &head;
   for (int i = 0; i < mp->maxsz / pagesz; i++) {
      struct framephy_struct *node = calloc(1, sizeof(*node));
      if (node == NULL) {
         while (head != NULL) {
            struct framephy_struct *old = head;
            head = old->fp_next;
            free(old);
         }
         return -1;
      }
      node->fpn = i;
      *tail = node;
      tail = &node->fp_next;
   }
   mp->free_fp_list = head;
   return 0;
}

int MEMPHY_get_freefp(struct memphy_struct *mp, addr_t *retfpn)
{
   if (mp == NULL || retfpn == NULL)
      return -1;
   struct framephy_struct *fp = mp->free_fp_list;

   if (fp == NULL)
      return -1;

   /* 
    * TODO manage free frame list
    */
   if (retfpn == NULL) //check
      return -1;
   *retfpn = fp->fpn;
   mp->free_fp_list = fp->fp_next;

   //*retfpn ..
   // cap nhat lai danh sach free frame

   /* 
    * TODO MEMPHY is iteratively used up until its exhausted
    * No garbage collector acting then it not been released
    */
   free(fp);

   return 0;
}

int MEMPHY_dump(struct memphy_struct *mp)
{
  /*
   * TODO dump memphy contnt mp->storage
   *     for tracing the memory content
   */
   if (mp == NULL || mp->storage == NULL || mp->maxsz <= 0)
      return -1;

   for (int i = 0; i < mp->maxsz; ++i) {
      printf("Address %u: value %u\n",
            (unsigned int)i,
            (unsigned int)(unsigned char)mp->storage[i]);
   }
   return 0;
}

int MEMPHY_put_freefp(struct memphy_struct *mp, addr_t fpn)
{
   if (mp == NULL || mp->maxsz <= 0 || fpn >= (addr_t)mp->maxsz / MM_PAGE_SIZE)
      return -1;
   for (struct framephy_struct *it = mp->free_fp_list; it != NULL; it = it->fp_next)
      if (it->fpn == fpn)
         return -1;
   struct framephy_struct *fp = mp->free_fp_list;
   struct framephy_struct *newnode = malloc(sizeof(struct framephy_struct));
   if (newnode == NULL)
      return -1;

   /* Create new node with value fpn */
   newnode->fpn = fpn;
   newnode->owner = NULL;
   newnode->fp_next = fp;
   mp->free_fp_list = newnode;

   return 0;
}

/*
 *  Init MEMPHY struct
 */
int init_memphy(struct memphy_struct *mp, addr_t max_size, int randomflg)
{
   if (mp == NULL || max_size < MM_PAGE_SIZE || max_size > INT32_MAX)
      return -1;
   *mp = (struct memphy_struct){0};
   mp->storage = calloc(max_size, sizeof(*mp->storage));
   if (mp->storage == NULL)
      return -1;
   mp->maxsz = (int)max_size;
   mp->rdmflg = randomflg != 0;
   if (MEMPHY_format(mp, (int)MM_PAGE_SIZE) != 0) {
      free(mp->storage);
      *mp = (struct memphy_struct){0};
      return -1;
   }
   return 0;
}

void destroy_memphy(struct memphy_struct *mp)
{
   struct framephy_struct *lists[] = {mp->free_fp_list, mp->used_fp_list};
   for (int i = 0; i < 2; ++i) {
      struct framephy_struct *node = lists[i];
      while (node != NULL) {
         struct framephy_struct *next = node->fp_next;
         free(node);
         node = next;
      }
   }
   free(mp->storage);
   *mp = (struct memphy_struct){0};
}

// #endif
