# Instalação

[English](INSTALL.md)

## Antes de começar

No PS5:

- homebrew já rodando (como chegar lá não é assunto deste projeto);
- [ShadowMount+](https://github.com/drakmor/ShadowMountPlus) com bibliotecas falsas globais (é o padrão dele);
- Payload Manager (`pldmgr`), que inicia o serviço a cada boot;
- um servidor FTP na porta 2121 e um carregador de ELF na porta 9021.

No computador:

- [uv](https://docs.astral.sh/uv/);
- `adb`, das Android platform-tools, no `PATH` ou dentro de `ANDROID_HOME`;
- os arquivos em `dist/`: compilados por você ([BUILDING.md](BUILDING.md), em inglês) ou do zip de uma release.

No Quest: modo desenvolvedor ligado, um cabo USB até o computador e "Permitir depuração USB" aceito dentro do
headset.

Feche qualquer jogo de VR no console.

## Instalar

### Com a janela (mais fácil)

No Windows, com o zip da release, dê dois cliques em `Install-Windows.bat`. Ele se oferece para instalar o uv
e o `adb` pelo winget, se faltarem, e abre o instalador no navegador. Em outros sistemas:

```sh
uv run --no-project python installer/ui.py
```

Ele procura o PS5 na sua rede (ou aceita o endereço), confere o que o console tem, espera o Quest e instala
com um botão. **Remover o Othervisor**, no fim da página, desfaz. A página só é servida para o seu próprio
computador.

### Pela linha de comando

```sh
uv run --no-project python othervisor.py install --host ENDERECO_DO_PS5
```

`ENDERECO_DO_PS5` é o endereço do console na sua rede (Configurações > Rede > Exibir status da conexão). A
variável de ambiente `PS5_HOST` também serve.

O que ele faz, em ordem:

1. para se `/data/shadowmount/fakelib` já tiver uma dessas bibliotecas vinda de outro projeto;
2. copia as quatro bibliotecas para `/data/shadowmount/fakelib` e as lê de volta para conferir;
3. copia o serviço para `/data/pldmgr/payloads/local/othervisor`, acrescenta ao `autoload.txt` (guardando uma
   cópia do original em `/data/othervisor`) e o inicia;
4. cria o atalho **Othervisor** na aba Mídia da tela inicial;
5. grava `/data/othervisor/config.ini` com a qualidade recomendada, se não existir;
6. instala o app no Quest e diz o próximo passo.

Rodar de novo é seguro. `--only libraries`, `--only ps5` ou `--only headset` fazem só uma parte.

## Primeira vez

1. Abra o **Othervisor** no headset (na biblioteca de apps, em fontes desconhecidas).
2. Ele acha o PS5 sozinho. O primeiro headset é aceito na hora; os próximos esperam você escolher
   **Permitir** na página do console (`http://ENDERECO_DO_PS5:9780`, ou o atalho).
3. No painel (clique os dois analógicos com os dois gatilhos puxados), abra **Conexão** e use o teste que
   configura tudo.
4. Inicie um jogo de PS VR2 do zero.

Se a sua rede bloqueia broadcast e o headset não aparece, ponha o endereço dele no campo de endereço do headset,
na página, nas opções avançadas.

## Conferir

```sh
uv run --no-project python othervisor.py status --host ENDERECO_DO_PS5
```

A partir da 0.3.5, `othervisor.py remember` guarda o seu PS5 e o seu headset, e aí nenhum comando precisa de `--host`.
`othervisor.py find` mostra os que estão por perto.

## Atualizar

A partir da 0.2.0, não precisa de computador nem de cabo:

1. **PS5**: feche o jogo de VR e aperte **Atualizar** na página (`http://ENDERECO_DO_PS5:9780`), ou **Atualizar PS5**
   no painel do headset, em **Conexão**. Se a versão nova não iniciar, a que você tinha volta.
2. **Headset**: no mesmo lugar do painel, aperte **Atualizar app** e confirme na janela que o Android abre. Na
   primeira vez, ele pede para permitir que o Othervisor instale apps. Depois, abra o app de novo.

O headset pega o app do PS5, então atualize o PS5 antes. Isso só vale para as versões oficiais: um app que você
compilou tem outra assinatura.

Para vir de uma versão anterior, ou se isso falhar, compile ou baixe os arquivos novos e rode `install` de novo. Os ajustes e os headsets permitidos continuam. Um
app assinado com outra chave não substitui o que está instalado; remova antes
(`adb uninstall dev.othervisor.quest`), o que apaga os ajustes do próprio app.

Se você tinha a versão anterior, chamada AnyVR, o `install` traz os ajustes dela e remove as partes dela do
console.

## Remover

```sh
uv run --no-project python othervisor.py uninstall --host ENDERECO_DO_PS5
adb uninstall dev.othervisor.quest
```

O primeiro comando remove o atalho, o serviço, as linhas dele no carregamento automático e as bibliotecas. Os
ajustes e logs em `/data/othervisor` ficam, a não ser que você acrescente `--erase-data`. Reinicie o console
depois.
