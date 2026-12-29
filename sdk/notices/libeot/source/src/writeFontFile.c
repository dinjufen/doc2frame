/* Copyright (c) 2013 Brennan T. Vincent <brennanv@email.arizona.edu>
 * This file is a part of libeot, which is licensed under the MPL license, version 2.0.
 * For full details, see the file LICENSE
 */

#include <stdio.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdlib.h>

#include <libeot/libeot.h>

#include "util/stream.h"
#include "lzcomp/liblzcomp.h"
#include "ctf/parseCTF.h"
const uint8_t ENCRYPTION_KEY = 0x50;

enum EOTError writeFontBuffer(const uint8_t *font, unsigned fontSize, bool compressed, bool encrypted, uint8_t **finalOutBuffer, unsigned *finalFontSize)
{
  enum EOTError result;
  uint8_t *buf = (uint8_t *)malloc(fontSize);
  for (unsigned i = 0; i < fontSize; ++i)
  {
    if (encrypted)
    {
      buf[i] = font[i] ^ ENCRYPTION_KEY;
    }
    else
    {
      buf[i] = font[i];
    }
  }
  uint8_t *ctfs[3] = {NULL, NULL, NULL};
  struct SFNTContainer *ctr = NULL;
  if (compressed)
  {
#ifndef DONT_UNCOMPRESS
    unsigned sizes[3];
    struct Stream sBuf = constructStream(buf, fontSize);
    result = unpackMtx(&sBuf, fontSize, ctfs, sizes);
    if (result != EOT_SUCCESS)
    {
      goto CLEANUP;
    }
    /* Deck SDK: an untransformed OpenType/CFF block has no glyf/loca. */
    if (sizes[0] >= 12 && sizes[0] <= (64u << 20) && ctfs[0] &&
        ctfs[0][0]==79 && ctfs[0][1]==84 && ctfs[0][2]==84 && ctfs[0][3]==79 &&
        sizes[1]==0 && sizes[2]==0) {
      *finalOutBuffer=ctfs[0]; *finalFontSize=sizes[0]; ctfs[0]=NULL;
      goto CLEANUP;
    }
    struct Stream streams[3];
    for (unsigned i = 0; i < 3; ++i)
    {
      streams[i] = constructStream(ctfs[i], sizes[i]);
    }
    struct Stream *streamPtrs[3] = {streams, streams + 1, streams + 2}; /* ugh */
    result = parseCTF(streamPtrs, &ctr);
    if (result != EOT_SUCCESS)
    {
      goto CLEANUP;
    }
    result = dumpContainer(ctr, finalOutBuffer, finalFontSize);
    if (result != EOT_SUCCESS)
    {
      goto CLEANUP;
    }
#else
    *finalOutBuffer = buf;
    *finalFontSize = fontSize;
#endif
  }
  else
  {
    *finalOutBuffer = buf;
    *finalFontSize = fontSize;
  }
  result = EOT_SUCCESS;
CLEANUP:
  if (*finalOutBuffer != buf)
  {
    free(buf);
  }
  for (unsigned i = 0; i < 3; ++i)
  {
    free(ctfs[i]);
  }
  if (ctr)
  {
    freeContainer(ctr);
  }
  return result;
}

enum EOTError writeFontFile(const uint8_t *font, unsigned fontSize, bool compressed, bool encrypted, FILE *outFile)
{
  enum EOTError result;
  uint8_t *finalBuf;
  unsigned finalFontSize;
  result = writeFontBuffer(font, fontSize, compressed, encrypted, &finalBuf, &finalFontSize);
  int itemsWritten = fwrite(finalBuf, 1, (long)finalFontSize, outFile);
  if (itemsWritten == finalFontSize)
  {
    result = EOT_SUCCESS;
  }
  else
  {
    result = EOT_FWRITE_ERROR;
  }
  free(finalBuf);
  return result;
}

/* vim:set shiftwidth=2 softtabstop=2 expandtab: */

