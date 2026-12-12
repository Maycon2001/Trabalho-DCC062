/*
 *  myfs.c - Implementacao do sistema de arquivos MyFS
 *
 *  Autores: SUPER_PROGRAMADORES_C
 *  Projeto: Trabalho Pratico II - Sistemas Operacionais
 *  Organizacao: Universidade Federal de Juiz de Fora
 *  Departamento: Dep. Ciencia da Computacao
 *
 */

#include <stdio.h>
#include <stdlib.h>
#include "myfs.h"
#include "vfs.h"
#include "inode.h"
#include "util.h"
#include <string.h>

#define INODE_RAIZ 1
#define BITS_POR_SETOR (DISK_SECTORDATASIZE * 8)

// Declaracoes globais
typedef struct
{
	int ocupado;
	Inode *inode;
	int tipo;
	unsigned int cursor;
} ArquivoDescritor;

// Tabela global de descritores
ArquivoDescritor tabelaDesArq[MAX_FDS];

// isso aqui é em relação a montagem do disco
unsigned int tamanhoBloco;
unsigned int totalBlocos;
unsigned int totalInodes;
unsigned int inicioDados;
unsigned int inicioBitmap;

Disk *discoMontado = NULL;
int sistemaMontado = 0;

// Funcao para verificacao se o sistema de arquivos está ocioso, ou seja,
// se nao ha quisquer descritores de arquivos em uso atualmente. Retorna
// um positivo se ocioso ou, caso contrario, 0.
int myFSIsIdle(Disk *d)
{

	for (int i = 0; i < MAX_FDS; i++)
	{

		if (tabelaDesArq[i].ocupado)
		{
			return 0;
		}
	}

	return 1;
}

// Funcao para formatacao de um disco com o novo sistema de arquivos
// com tamanho de blocos igual a blockSize. Retorna o numero total de
// blocos disponiveis no disco, se formatado com sucesso. Caso contrario,
// retorna -1.
int myFSFormat(Disk *d, unsigned int blockSize)
{
	if (!d || blockSize == 0 || blockSize % DISK_SECTORDATASIZE)
		return -1;

	unsigned long tDisco = diskGetNumSectors(d);
	unsigned long sectReservaInode = tDisco / 16;
	unsigned long tInode = sectReservaInode * inodeNumInodesPerSector();
	unsigned long setBitmap = inodeAreaBeginSector() + sectReservaInode;
	unsigned long setPorBloco = blockSize / DISK_SECTORDATASIZE;
	if (sectReservaInode == 0 || setBitmap >= tDisco)
		return -1;

	unsigned long nSetBitmap = ((tDisco - setBitmap) / setPorBloco + BITS_POR_SETOR - 1) / BITS_POR_SETOR;
	unsigned long setDados = setBitmap + nSetBitmap;
	if (setDados >= tDisco)
		return -1;
	unsigned long tBloco = (tDisco - setDados) / setPorBloco;
	if (tBloco == 0)
		return -1;

	unsigned char setor[DISK_SECTORDATASIZE] = {0};
	ul2char(blockSize, &setor[0]);
	ul2char(tBloco, &setor[4]);
	ul2char(tInode, &setor[8]);
	ul2char(setDados, &setor[12]);
	ul2char(setBitmap, &setor[16]);
	if (diskWriteSector(d, 1, setor) < 0)
		return -1;

	for (unsigned long i = 1; i <= tInode; i++)
	{
		Inode *in = inodeCreate(i, d);
		if (!in)
			return -1;
		free(in);
	}

	unsigned char mapa[DISK_SECTORDATASIZE] = {0};
	for (unsigned long i = 0; i < nSetBitmap; i++)
	{
		mapa[0] = (i == 0) ? 1 : 0;
		if (diskWriteSector(d, setBitmap + i, mapa) < 0)
			return -1;
	}

	Inode *raiz = inodeLoad(INODE_RAIZ, d);
	if (!raiz)
		return -1;
	inodeSetFileType(raiz, FILETYPE_DIR);
	inodeSetRefCount(raiz, 1);
	int ret = inodeAddBlock(raiz, setDados);
	free(raiz);
	if (ret < 0)
		return -1;

	return tBloco;
}

// Funcao para montagem/desmontagem do sistema de arquivos, se possível.
// Na montagem (x=1) e' a chance de se fazer inicializacoes, como carregar
// o superbloco na memoria. Na desmontagem (x=0), quaisquer dados pendentes
// de gravacao devem ser persistidos no disco. Retorna um positivo se a
// montagem ou desmontagem foi bem sucedida ou, caso contrario, 0.
int myFSxMount(Disk *d, int x)
{
	unsigned char setor[DISK_SECTORDATASIZE];

	if (d == NULL)
		return 0;

	if (x == 1)
	{
		if (sistemaMontado)
			return 0;

		if (diskReadSector(d, 1, setor) < 0)
			return 0;

		char2ul(&setor[0], &tamanhoBloco);
		char2ul(&setor[4], &totalBlocos);
		char2ul(&setor[8], &totalInodes);
		char2ul(&setor[12], &inicioDados);
		char2ul(&setor[16], &inicioBitmap);

		if (tamanhoBloco == 0 ||
			tamanhoBloco % DISK_SECTORDATASIZE != 0 ||
			totalBlocos == 0 ||
			totalInodes == 0)
			return 0;

		if (inicioBitmap >= inicioDados ||
			inicioDados >= diskGetNumSectors(d))
			return 0;

		discoMontado = d;
		sistemaMontado = 1;

		return 1;
	}

	else if (x == 0)
	{
		if (!sistemaMontado || discoMontado != d)
			return 0;

		if (!myFSIsIdle(d))
			return 0;

		discoMontado = NULL;
		sistemaMontado = 0;

		return 1;
	}

	return 0;
}

// Funcao para abertura de um arquivo, a partir do caminho especificado
// em path, no disco montado especificado em d, no modo Read/Write,
// criando o arquivo se nao existir. Retorna um descritor de arquivo,
// em caso de sucesso. Retorna -1, caso contrario.
int myFSOpen(Disk *d, const char *path)
{

	if (!sistemaMontado || d != discoMontado || !path || path[0] != '/')
		return -1;

	int fd = 0;
	while (fd < MAX_FDS && tabelaDesArq[fd].ocupado)
		fd++;
	if (fd == MAX_FDS)
		return -1;

	Inode *atual = inodeLoad(1, d);
	const char *p = path + 1;

	while (atual)
	{
		size_t n = strcspn(p, "/");
		int ultimo = (p[n] == '\0');
		if (n == 0 || n > MAX_FILENAME_LENGTH || inodeGetFileType(atual) != FILETYPE_DIR)
			break;

		unsigned char setor[DISK_SECTORDATASIZE];
		unsigned int num = 0, tam = inodeGetFileSize(atual);
		for (unsigned int pos = 0; pos < tam && !num; pos += DISK_SECTORDATASIZE)
		{
			unsigned int end = inodeGetBlockAddr(atual, pos / tamanhoBloco);
			if (!end || diskReadSector(d, end + pos % tamanhoBloco / DISK_SECTORDATASIZE, setor) < 0)
			{
				free(atual);
				return -1;
			}
			if (strncmp((char *)setor + 4, p, n) == 0 && setor[4 + n] == '\0')
				char2ul(setor, &num);
		}

		Inode *prox = NULL;
		if (num)
			prox = inodeLoad(num, d);
		else if (ultimo)
		{

			num = inodeFindFreeInode(1, d);
			if (!num || num > totalInodes)
				break;

			unsigned int precisa = (tam && tam % tamanhoBloco == 0) ? 2 : 1;
			unsigned int blocos[2], achados = 0;
			unsigned char mapa[DISK_SECTORDATASIZE];
			for (unsigned int b = 0; b < totalBlocos && achados < precisa; b++)
			{
				unsigned int bit = b % (DISK_SECTORDATASIZE * 8);
				unsigned int s = inicioBitmap + b / (DISK_SECTORDATASIZE * 8);
				if (bit == 0 && diskReadSector(d, s, mapa) < 0)
					break;
				if (!(mapa[bit / 8] & (1 << (bit % 8))))
				{
					mapa[bit / 8] |= 1 << (bit % 8);
					if (diskWriteSector(d, s, mapa) < 0)
						break;
					blocos[achados++] = inicioDados + b * (tamanhoBloco / DISK_SECTORDATASIZE);
				}
			}
			if (achados < precisa)
				break;

			prox = inodeLoad(num, d);
			if (!prox)
				break;
			inodeSetFileType(prox, FILETYPE_REGULAR);
			inodeSetFileSize(prox, 0);
			inodeSetRefCount(prox, 1);
			if (inodeAddBlock(prox, blocos[0]) < 0 ||
				(precisa == 2 && inodeAddBlock(prox, blocos[1]) < 0))
			{
				free(prox);
				break;
			}

			memset(setor, 0, sizeof(setor));
			ul2char(num, setor);
			memcpy(setor + 4, p, n);
			unsigned int end = inodeGetBlockAddr(atual, tam / tamanhoBloco);
			inodeSetFileSize(atual, tam + DISK_SECTORDATASIZE);
			if (!end || diskWriteSector(d, end + tam % tamanhoBloco / DISK_SECTORDATASIZE, setor) < 0 ||
				inodeSave(atual) < 0)
			{
				free(prox);
				break;
			}
		}

		free(atual);
		atual = prox;

		if (atual && ultimo)
		{
			if (inodeGetFileType(atual) != FILETYPE_REGULAR)
				break;
			tabelaDesArq[fd].ocupado = 1;
			tabelaDesArq[fd].inode = atual;
			tabelaDesArq[fd].tipo = FILETYPE_REGULAR;
			tabelaDesArq[fd].cursor = 0;
			return fd + 1;
		}
		p += n + 1;
	}

	free(atual);
	return -1;
}

// Funcao para a leitura de um arquivo, a partir de um descritor de arquivo
// existente. Os dados devem ser lidos a partir da posicao atual do cursor
// e copiados para buf. Terao tamanho maximo de nbytes. Ao fim, o cursor
// deve ter posicao atualizada para que a proxima operacao ocorra a partir
// do próximo byte apos o ultimo lido. Retorna o numero de bytes
// efetivamente lidos em caso de sucesso ou -1, caso contrario.
int myFSRead(int fd, char *buf, unsigned int nbytes)
{
	if (fd < 1 || fd > MAX_FDS || !sistemaMontado || discoMontado == NULL)
		return -1;
	if (buf == NULL && nbytes > 0)
		return -1;

	int indice = fd - 1;
	ArquivoDescritor *descritor = &tabelaDesArq[indice];
	if (!descritor->ocupado || descritor->inode == NULL ||
	    descritor->tipo != FILETYPE_REGULAR)
		return -1;
	if (nbytes == 0)
		return 0;
	if (tamanhoBloco == 0 || tamanhoBloco % DISK_SECTORDATASIZE != 0)
		return -1;

	Inode *inode = descritor->inode;
	unsigned int tamanhoArquivo = inodeGetFileSize(inode);
	if (descritor->cursor >= tamanhoArquivo)
		return 0;

	unsigned int quantidade = nbytes;
	if (quantidade > tamanhoArquivo - descritor->cursor)
		quantidade = tamanhoArquivo - descritor->cursor;

	unsigned int lidos = 0;
	while (lidos < quantidade)
	{
		unsigned int posicao = descritor->cursor;
		unsigned int numeroBloco = posicao / tamanhoBloco;
		unsigned int offsetBloco = posicao % tamanhoBloco;
		unsigned int enderecoBloco = inodeGetBlockAddr(inode, numeroBloco);
		if (enderecoBloco == 0)
			return lidos > 0 ? (int)lidos : -1;

		unsigned int offsetSetor = offsetBloco % DISK_SECTORDATASIZE;
		unsigned int setorNoBloco = offsetBloco / DISK_SECTORDATASIZE;
		unsigned int enderecoSetor = enderecoBloco + setorNoBloco;
		unsigned int copiar = quantidade - lidos;
		unsigned int espacoSetor = DISK_SECTORDATASIZE - offsetSetor;
		unsigned int espacoBloco = tamanhoBloco - offsetBloco;
		if (copiar > espacoSetor) copiar = espacoSetor;
		if (copiar > espacoBloco) copiar = espacoBloco;

		unsigned char setor[DISK_SECTORDATASIZE];
		if (diskReadSector(discoMontado, enderecoSetor, setor) < 0)
			return lidos > 0 ? (int)lidos : -1;

		memcpy(buf + lidos, setor + offsetSetor, copiar);
		lidos += copiar;
		descritor->cursor += copiar;
	}

	return (int)lidos;
}

/*
 * Procura um bloco livre no bitmap, marca-o como ocupado e devolve
 * seu endereco inicial em setores. Retorna 0 em sucesso e -1 em falha.
 */
static int myFSAllocateBlock(unsigned int *enderecoBloco)
{
	if (!discoMontado || !enderecoBloco || tamanhoBloco == 0 ||
	    tamanhoBloco % DISK_SECTORDATASIZE != 0)
		return -1;

	unsigned char mapa[DISK_SECTORDATASIZE];
	const unsigned int bitsPorSetor = DISK_SECTORDATASIZE * 8;

	for (unsigned int b = 0; b < totalBlocos; b++)
	{
		unsigned int bit = b % bitsPorSetor;
		unsigned int setorMapa = inicioBitmap + b / bitsPorSetor;

		if (diskReadSector(discoMontado, setorMapa, mapa) < 0)
			return -1;

		if ((mapa[bit / 8] & (1u << (bit % 8))) == 0)
		{
			mapa[bit / 8] |= (unsigned char)(1u << (bit % 8));
			if (diskWriteSector(discoMontado, setorMapa, mapa) < 0)
				return -1;

			*enderecoBloco = inicioDados +
			                 b * (tamanhoBloco / DISK_SECTORDATASIZE);
			return 0;
		}
	}

	return -1; /* Nao ha blocos livres. */
}

int myFSWrite(int fd, const char *buf, unsigned int nbytes)
{
	if (fd < 1 || fd > MAX_FDS || !sistemaMontado ||
	    discoMontado == NULL || (buf == NULL && nbytes > 0) ||
	    tamanhoBloco == 0 ||
	    tamanhoBloco % DISK_SECTORDATASIZE != 0)
		return -1;

	int indice = fd - 1;
	ArquivoDescritor *descritor = &tabelaDesArq[indice];

	if (!descritor->ocupado || descritor->inode == NULL ||
	    descritor->tipo != FILETYPE_REGULAR)
		return -1;
 
	if (nbytes == 0)
		return 0;

	Inode *inode = descritor->inode;
	unsigned int cursorInicial = descritor->cursor;
	unsigned int tamanhoAntigo = inodeGetFileSize(inode);
	unsigned int escritos = 0;

	while (escritos < nbytes)
	{
		unsigned int posicao = cursorInicial + escritos;
		unsigned int numeroBloco = posicao / tamanhoBloco;
		unsigned int offsetBloco = posicao % tamanhoBloco;
		unsigned int enderecoBloco = inodeGetBlockAddr(inode, numeroBloco);

		/* Aloca um bloco quando a posicao ainda nao possui endereco. */
		if (enderecoBloco == 0)
		{
			if (myFSAllocateBlock(&enderecoBloco) < 0)
				break;

			if (inodeAddBlock(inode, enderecoBloco) < 0)
				break;
		}

		unsigned int offsetSetor = offsetBloco % DISK_SECTORDATASIZE;
		unsigned int setorNoBloco = offsetBloco / DISK_SECTORDATASIZE;
		unsigned int enderecoSetor = enderecoBloco + setorNoBloco;
		unsigned int espacoSetor = DISK_SECTORDATASIZE - offsetSetor;
		unsigned int quantidade = nbytes - escritos;

		if (quantidade > espacoSetor)
			quantidade = espacoSetor;

		unsigned char setor[DISK_SECTORDATASIZE];

		/* Preserva os bytes do setor que nao serao sobrescritos. */
		if (diskReadSector(discoMontado, enderecoSetor, setor) < 0)
			break;

		memcpy(setor + offsetSetor, buf + escritos, quantidade);

		if (diskWriteSector(discoMontado, enderecoSetor, setor) < 0)
			break;

		escritos += quantidade;
	}

	if (escritos > 0)
	{
		unsigned int novoCursor = cursorInicial + escritos;
		unsigned int novoTamanho = tamanhoAntigo;

		if (novoCursor > novoTamanho)
			novoTamanho = novoCursor;

		inodeSetFileSize(inode, novoTamanho);
		descritor->cursor = novoCursor;

		if (inodeSave(inode) < 0)
			return -1;
	}

	return escritos > 0 ? (int)escritos : -1;
}

// Funcao para fechar um arquivo, a partir de um descritor de arquivo
// existente. Retorna 0 caso bem sucedido, ou -1 caso contrario
int myFSClose(int fd)
{
	if (fd < 1 || fd > MAX_FDS)
		return -1;

	int indice = fd - 1;
	ArquivoDescritor *descritor = &tabelaDesArq[indice];

	if (!descritor->ocupado || descritor->inode == NULL ||
	    descritor->tipo != FILETYPE_REGULAR)
		return -1;

	/* Persiste os metadados antes de liberar o descritor. */
	if (inodeSave(descritor->inode) < 0)
		return -1;

	free(descritor->inode);
	descritor->inode = NULL;
	descritor->cursor = 0;
	descritor->tipo = 0;
	descritor->ocupado = 0;

	return 0;
}

// Funcao para abertura de um diretorio, a partir do caminho
// especificado em path, no disco indicado por d, no modo Read/Write,
// criando o diretorio se nao existir. Retorna um descritor de arquivo,
// em caso de sucesso. Retorna -1, caso contrario.
int myFSOpenDir(Disk *d, const char *path)
{
	return -1;
}

// Funcao para a leitura de um diretorio, identificado por um descritor
// de arquivo existente. Os dados lidos correspondem a uma entrada de
// diretorio na posicao atual do cursor no diretorio. O nome da entrada
// e' copiado para filename, como uma string terminada em \0 (max 255+1).
// O numero do inode correspondente 'a entrada e' copiado para inumber.
// Retorna 1 se uma entrada foi lida, 0 se fim de diretorio ou -1 caso
// mal sucedido
int myFSReadDir(int fd, char *filename, unsigned int *inumber)
{
	return -1;
}

// Funcao para adicionar uma entrada a um diretorio, identificado por um
// descritor de arquivo existente. A nova entrada tera' o nome indicado
// por filename e apontara' para o numero de i-node indicado por inumber.
// Retorna 0 caso bem sucedido, ou -1 caso contrario.
int myFSLink(int fd, const char *filename, unsigned int inumber)
{
	return -1;
}

// Funcao para remover uma entrada existente em um diretorio,
// identificado por um descritor de arquivo existente. A entrada e'
// identificada pelo nome indicado em filename. Retorna 0 caso bem
// sucedido, ou -1 caso contrario.
int myFSUnlink(int fd, const char *filename)
{
	return -1;
}

// Funcao para fechar um diretorio, identificado por um descritor de
// arquivo existente. Retorna 0 caso bem sucedido, ou -1 caso contrario.
int myFSCloseDir(int fd)
{
	return -1;
}

// Funcao para instalar seu sistema de arquivos no S.O., registrando-o junto
// ao virtual FS (vfs). Retorna um identificador unico (slot), caso
// o sistema de arquivos tenha sido registrado com sucesso.
// Caso contrario, retorna -1
int installMyFS(void)
{
	/* O VFS conserva este ponteiro, entao FSInfo tem duracao estatica. */
	static FSInfo informacoesMyFS = {
		'M',
		"MyFS",
		myFSIsIdle,
		myFSFormat,
		myFSxMount,
		myFSOpen,
		myFSRead,
		myFSWrite,
		myFSClose,
		myFSOpenDir,
		myFSReadDir,
		myFSLink,
		myFSUnlink,
		myFSCloseDir
	};

	return vfsRegisterFS(&informacoesMyFS);
}
