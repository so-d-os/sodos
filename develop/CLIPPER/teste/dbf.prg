REQUEST DBFCDX, DBFNTX, DBFFPT
PROCEDURE Main()
   LOCAL i, a := { "Maria", "Jose", "Ana", "Pedro", "Carlos", "Beatriz", "Zeca", "Davi" }
   SET DATE BRITISH
   ? "RDD padrao:", rddSetDefault()
   dbCreate( "CLI", { { "COD", "N", 5, 0 }, { "NOME", "C", 20, 0 }, { "NASC", "D", 8, 0 }, { "SALDO", "N", 10, 2 }, { "ATIVO", "L", 1, 0 }, { "OBS", "M", 10, 0 } } )
   USE CLI NEW EXCLUSIVE
   ? "Aberto:", Used(), NetErr(), Alias()
   FOR i := 1 TO Len( a )
      APPEND BLANK
      REPLACE COD WITH i * 10, NOME WITH a[ i ], NASC WITH Date() - i * 365, SALDO WITH i * 123.45, ATIVO WITH i % 2 == 0, OBS WITH "memo do " + a[ i ]
   NEXT
   ? "Registros:", RecCount(), LastRec()
   INDEX ON NOME TO CLINOME
   ? "Indice NTX:", IndexOrd(), IndexKey()
   GO TOP
   DO WHILE ! Eof()
      ? RecNo(), COD, NOME, NASC, SALDO, ATIVO, OBS
      SKIP
   ENDDO
   SEEK "Pedro"
   ? "SEEK Pedro:", Found(), RecNo(), COD
   SEEK "Xuxa"
   ? "SEEK Xuxa:", Found(), Eof()
   ? "RLock:", ( dbGoto( 3 ), RLock() ), "FLock:", FLock()
   DELETE
   PACK
   ? "Depois do PACK:", RecCount()
   SUM SALDO TO i
   ? "Soma:", i
   USE
   USE CLI NEW SHARED VIA "DBFCDX"
   ? "CDX aberto:", Used(), rddName()
   INDEX ON COD TAG COD
   INDEX ON Upper( NOME ) TAG NOME
   ? "Tags:", OrdCount(), OrdName( 1 ), OrdName( 2 )
   SET ORDER TO TAG NOME
   GO BOTTOM
   ? "Ultimo por nome:", NOME, COD
   SEEK "BEA"
   ? "SEEK BEA:", Found(), NOME
   USE
   ? "Arquivos:", Len( Directory( "CLI*.*" ) )
   AEval( Directory( "CLI*.*" ), {| x | QOut( x[ 1 ], x[ 2 ] ) } )
   ? "Macro:", &( "2 + 3 * 4" ), Eval( &( "{|x| x * 2}" ), 21 )
   ? "Regex:", hb_regexLike( "^[A-Z]+[0-9]{2}$", "ABC12" ), "ZLib:", Len( hb_ZCompress( Replicate( "a", 1000 ) ) )
   ? "Hash:", hb_MD5( "abc" ), hb_jsonEncode( { "a" => 1, "b" => { 1, 2 } } )
   Inkey( 0 )
   RETURN
