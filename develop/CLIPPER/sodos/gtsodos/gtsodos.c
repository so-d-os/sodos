/*
 * Video subsystem for SODOS (GTSODOS)
 *
 * Tela de celulas do kernel do SODOS: k_vput (caractere | cor << 8, a cor
 * no formato do DOS), k_cursor, k_textsize e k_trygetc. Vale no modo texto
 * e numa janela do Command do WIN. Com a saida desviada nao ha tela de
 * celulas: hb_sodos_init() (src/vm/hbsodos.c) escolhe o GTSTD.
 */

/* NOTE: User programs should never call this layer directly! */

#define HB_GT_NAME  SODOS

#include "hbgtcore.h"
#include "hbinit.h"
#include "hbapiitm.h"
#include "inkey.ch"

/* kernel do SODOS (so.h): os nomes k_* recebem os argumentos em registradores */
int  k_vput( int row, int col, const unsigned short * cells, int n );
void k_cursor( int row, int col );
int  k_textsize( int * cols, int * rows );
int  k_trygetc( void );

#define SODOS_KEY_UP      0x100
#define SODOS_KEY_DOWN    0x101
#define SODOS_KEY_LEFT    0x102
#define SODOS_KEY_RIGHT   0x103
#define SODOS_KEY_PGUP    0x104
#define SODOS_KEY_PGDN    0x105
#define SODOS_KEY_HOME    0x106
#define SODOS_KEY_END     0x107
#define SODOS_KEY_DEL     0x108
#define SODOS_KEY_INS     0x109
#define SODOS_KEY_F0      0x140
#define SODOS_KEY_RESIZE  0x1F0

#define SODOS_MAX_COLS    512

static int s_GtId;
static HB_GT_FUNCS SuperTable;
#define HB_GTSUPER   ( &SuperTable )
#define HB_GTID_PTR  ( &s_GtId )

static int s_iRows = 25, s_iCols = 80;
static int s_iCurRow = -2, s_iCurCol = -1;

static void hb_gt_sodos_GetSize( void )
{
   int iCols = 80, iRows = 25;

   k_textsize( &iCols, &iRows );
   if( iRows < 1 )
      iRows = 25;
   if( iCols < 1 )
      iCols = 80;
   if( iCols > SODOS_MAX_COLS )
      iCols = SODOS_MAX_COLS;
   s_iRows = iRows;
   s_iCols = iCols;
}

static void hb_gt_sodos_Init( PHB_GT pGT, HB_FHANDLE hFilenoStdin, HB_FHANDLE hFilenoStdout, HB_FHANDLE hFilenoStderr )
{
   HB_TRACE( HB_TR_DEBUG, ( "hb_gt_sodos_Init(%p,%p,%p,%p)", ( void * ) pGT, ( void * ) ( HB_PTRUINT ) hFilenoStdin, ( void * ) ( HB_PTRUINT ) hFilenoStdout, ( void * ) ( HB_PTRUINT ) hFilenoStderr ) );

   hb_gt_sodos_GetSize();

   HB_GTSUPER_INIT( pGT, hFilenoStdin, hFilenoStdout, hFilenoStderr );
   HB_GTSELF_RESIZE( pGT, s_iRows, s_iCols );
   HB_GTSELF_SETFLAG( pGT, HB_GTI_COMPATBUFFER, HB_TRUE );
   HB_GTSELF_SEMICOLD( pGT );
}

static void hb_gt_sodos_Exit( PHB_GT pGT )
{
   int iRow, iCol, iStyle;

   HB_TRACE( HB_TR_DEBUG, ( "hb_gt_sodos_Exit(%p)", ( void * ) pGT ) );

   HB_GTSELF_REFRESH( pGT );
   HB_GTSELF_GETSCRCURSOR( pGT, &iRow, &iCol, &iStyle );
   HB_GTSUPER_EXIT( pGT );

   /* o cursor volta a aparecer para o prompt */
   if( iRow >= 0 && iRow < s_iRows && iCol >= 0 && iCol < s_iCols )
      k_cursor( iRow, iCol );
}

static int hb_gt_sodos_ReadKey( PHB_GT pGT, int iEventMask )
{
   int c;

   HB_TRACE( HB_TR_DEBUG, ( "hb_gt_sodos_ReadKey(%p,%d)", ( void * ) pGT, iEventMask ) );

   HB_SYMBOL_UNUSED( iEventMask );

   c = k_trygetc();
   if( c <= 0 )
      return 0;

   switch( c )
   {
      case '\n':              return K_ENTER;
      case 127:               return K_BS;
      case SODOS_KEY_UP:      return K_UP;
      case SODOS_KEY_DOWN:    return K_DOWN;
      case SODOS_KEY_LEFT:    return K_LEFT;
      case SODOS_KEY_RIGHT:   return K_RIGHT;
      case SODOS_KEY_PGUP:    return K_PGUP;
      case SODOS_KEY_PGDN:    return K_PGDN;
      case SODOS_KEY_HOME:    return K_HOME;
      case SODOS_KEY_END:     return K_END;
      case SODOS_KEY_DEL:     return K_DEL;
      case SODOS_KEY_INS:     return K_INS;
      case SODOS_KEY_RESIZE:
         hb_gt_sodos_GetSize();
         HB_GTSELF_RESIZE( pGT, s_iRows, s_iCols );
         return HB_K_RESIZE;
   }
   if( c == SODOS_KEY_F0 + 1 )
      return K_F1;
   if( c >= SODOS_KEY_F0 + 2 && c <= SODOS_KEY_F0 + 10 )
      return K_F2 - ( c - ( SODOS_KEY_F0 + 2 ) );
   if( c == SODOS_KEY_F0 + 11 )
      return K_F11;
   if( c == SODOS_KEY_F0 + 12 )
      return K_F12;
   if( c > 255 )
      return 0;

   return c;
}

static const char * hb_gt_sodos_Version( PHB_GT pGT, int iType )
{
   HB_TRACE( HB_TR_DEBUG, ( "hb_gt_sodos_Version(%p,%d)", ( void * ) pGT, iType ) );

   HB_SYMBOL_UNUSED( pGT );

   if( iType == 0 )
      return HB_GT_DRVNAME( HB_GT_NAME );

   return "Harbour Terminal: SODOS text cells";
}

static void hb_gt_sodos_Redraw( PHB_GT pGT, int iRow, int iCol, int iSize )
{
   unsigned short cells[ SODOS_MAX_COLS ];
   int iColor, iLen = 0;
   HB_BYTE bAttr;
   HB_UCHAR uc;

   HB_TRACE( HB_TR_DEBUG, ( "hb_gt_sodos_Redraw(%p,%d,%d,%d)", ( void * ) pGT, iRow, iCol, iSize ) );

   while( iLen < iSize && iLen < SODOS_MAX_COLS )
   {
      if( ! HB_GTSELF_GETSCRUC( pGT, iRow, iCol + iLen, &iColor, &bAttr, &uc, HB_TRUE ) )
         break;
      cells[ iLen++ ] = ( unsigned short ) ( uc | ( ( iColor & 0xFF ) << 8 ) );
   }
   if( iLen > 0 )
      k_vput( iRow, iCol, cells, iLen );
}

static void hb_gt_sodos_Refresh( PHB_GT pGT )
{
   int iRow, iCol, iStyle;

   HB_TRACE( HB_TR_DEBUG, ( "hb_gt_sodos_Refresh(%p)", ( void * ) pGT ) );

   HB_GTSUPER_REFRESH( pGT );
   HB_GTSELF_GETSCRCURSOR( pGT, &iRow, &iCol, &iStyle );

   if( iStyle == SC_NONE || iRow < 0 || iCol < 0 || iRow >= s_iRows || iCol >= s_iCols )
      iRow = iCol = -1;
   if( iRow != s_iCurRow || iCol != s_iCurCol )
   {
      k_cursor( iRow, iCol );
      s_iCurRow = iRow;
      s_iCurCol = iCol;
   }
}

/* *********************************************************************** */

static HB_BOOL hb_gt_FuncInit( PHB_GT_FUNCS pFuncTable )
{
   HB_TRACE( HB_TR_DEBUG, ( "hb_gt_FuncInit(%p)", ( void * ) pFuncTable ) );

   pFuncTable->Init    = hb_gt_sodos_Init;
   pFuncTable->Exit    = hb_gt_sodos_Exit;
   pFuncTable->ReadKey = hb_gt_sodos_ReadKey;
   pFuncTable->Version = hb_gt_sodos_Version;
   pFuncTable->Redraw  = hb_gt_sodos_Redraw;
   pFuncTable->Refresh = hb_gt_sodos_Refresh;

   return HB_TRUE;
}

/* *********************************************************************** */

#include "hbgtreg.h"

/* *********************************************************************** */
