/* hbsodos.c - apoio do Harbour no SODOS (entra na HBVM.LIB).
 *
 * 1. hb_sodos_init(): chama as funcoes de inicializacao dos modulos
 *    (tabelas de simbolos dos .prg, codepages, RDDs, GTs). O cc nao tem
 *    __attribute__((constructor)); cada modulo deixa um registro marcado na
 *    area de dados (include/hbinit.h) e aqui a imagem do programa e
 *    percorrida, desta funcao ate o fim dos dados, atras dos registros.
 * 2. Funcoes do POSIX que a libc do SODOS ainda nao tem. */
#include <errno.h>
#include <stdarg.h>
#include <string.h>
#include <time.h>
#include <unistd.h>
#include "hbapi.h"
#include "hbinit.h"

/* fim dos dados do .EXE: o link define sempre (comeco da tabela .init_array) */
extern char __init_array_start[];

int k_textsize( int * cols, int * rows );  /* kernel do SODOS (so.h) */
extern void hb_gtSetDefault( const char * szGtName );

void hb_sodos_init( void )
{
   static int s_done = 0;
   unsigned int m1 = HB_SODOS_CTOR_M1, m2 = HB_SODOS_CTOR_M2, m3 = HB_SODOS_CTOR_M3;
   unsigned int * p = ( unsigned int * ) ( ( unsigned int ) ( char * ) hb_sodos_init & ~3u );
   unsigned int * e = ( unsigned int * ) __init_array_start;

   if( s_done )
      return;
   s_done = 1;
   /* sem tela de celulas (saida desviada, API): o terminal e o GTSTD */
   {
      int iCols, iRows;
      if( k_textsize( &iCols, &iRows ) != 0 )
         hb_gtSetDefault( "std" );
   }
   for( ; p + 4 <= e; p++ )
   {
      if( p[ 0 ] == m1 && p[ 1 ] == m2 && p[ 3 ] == m3 )
      {
         ( ( HB_SODOS_CTOR * ) p )->fn();
         p += 3;
      }
   }
}

/* ---------- o que falta na libc/POSIX.DLL do SODOS ---------- */
#include <stdlib.h>
#include <sys/types.h>
#include <sys/stat.h>
#include <sys/select.h>
#include <sys/times.h>
#include <sys/statvfs.h>
#include <utime.h>

/* Sem select na libc: arquivos em disco estao sempre prontos; o teclado
 * (descritor 0) so quando ha tecla (sodos_stdin_ready, da POSIX.DLL). Sem
 * isso a vm, que consulta o teclado de tempos em tempos, ficava presa num
 * read() ate alguem digitar. */
int sodos_stdin_ready( void );

static int hb_sodos_select1( int n, fd_set * r, fd_set * w, int fApply )
{
   int fd, c = 0;

   for( fd = 0; fd < n && fd < FD_SETSIZE; fd++ )
   {
      if( r && FD_ISSET( fd, r ) )
      {
         if( fd != 0 || sodos_stdin_ready() > 0 )
            c++;
         else if( fApply )
            FD_CLR( fd, r );
      }
      if( w && FD_ISSET( fd, w ) )
         c++;
   }
   return c;
}

int select( int n, fd_set * r, fd_set * w, fd_set * e, struct timeval * tv )
{
   int c;

   if( e )
      memset( e, 0, sizeof( fd_set ) );
   c = hb_sodos_select1( n, r, w, 0 );
   if( c == 0 && ( tv == NULL || tv->tv_sec != 0 || tv->tv_usec != 0 ) )
   {
      /* espera em fatias de 10 ms ate o tempo pedido (ou sem limite) */
      long lLeft = tv ? ( long ) ( tv->tv_sec * 1000 + tv->tv_usec / 1000 ) : -1;

      while( c == 0 && lLeft != 0 )
      {
         usleep( 10000 );
         if( lLeft > 0 )
            lLeft = lLeft > 10 ? lLeft - 10 : 0;
         c = hb_sodos_select1( n, r, w, 0 );
      }
   }
   return hb_sodos_select1( n, r, w, 1 );
}

ssize_t pread( int fd, void * buf, size_t n, off_t off )
{
   off_t old = lseek( fd, 0, SEEK_CUR );
   ssize_t r;

   if( old == ( off_t ) -1 || lseek( fd, off, SEEK_SET ) == ( off_t ) -1 )
      return -1;
   r = read( fd, buf, n );
   lseek( fd, old, SEEK_SET );
   return r;
}

ssize_t pwrite( int fd, const void * buf, size_t n, off_t off )
{
   off_t old = lseek( fd, 0, SEEK_CUR );
   ssize_t r;

   if( old == ( off_t ) -1 || lseek( fd, off, SEEK_SET ) == ( off_t ) -1 )
      return -1;
   r = write( fd, buf, n );
   lseek( fd, old, SEEK_SET );
   return r;
}

clock_t times( struct tms * t )
{
   clock_t c = clock();

   if( t )
   {
      t->tms_utime = c;
      t->tms_stime = t->tms_cutime = t->tms_cstime = 0;
   }
   return c;
}

static int hb_sodos_nosys( void )
{
   errno = ENOSYS;
   return -1;
}

int utime( const char * path, const struct utimbuf * t ) { ( void ) path; ( void ) t; return hb_sodos_nosys(); }
int statvfs( const char * path, struct statvfs * st ) { ( void ) path; ( void ) st; return hb_sodos_nosys(); }
int symlink( const char * target, const char * path ) { ( void ) target; ( void ) path; return hb_sodos_nosys(); }
int link( const char * oldpath, const char * newpath ) { ( void ) oldpath; ( void ) newpath; return hb_sodos_nosys(); }
/* FAT: sem permissoes nem donos */
int chmod( const char * path, mode_t mode ) { ( void ) path; ( void ) mode; return 0; }
int setuid( uid_t uid ) { ( void ) uid; return 0; }
int setgid( gid_t gid ) { ( void ) gid; return 0; }
void _exit( int code ) { exit( code ); }

/* O fcntl da libc so devolve ENOSYS. O SODOS nao tem travas de arquivo
 * entre processos: as travas (RLOCK/FLOCK dos DBF) sempre dao certo aqui e
 * valem dentro do programa, pelo controle do proprio Harbour. */
#include <fcntl.h>

int fcntl( int fd, int cmd, ... )
{
   switch( cmd )
   {
      case F_DUPFD:
         return dup( fd );
      case F_GETFL:
         return O_RDWR;
      case F_GETLK:
      {
         va_list ap;
         struct flock * fl;

         va_start( ap, cmd );
         fl = va_arg( ap, struct flock * );
         va_end( ap );
         if( fl )
            fl->l_type = F_UNLCK;
         return 0;
      }
   }
   return 0;
}
