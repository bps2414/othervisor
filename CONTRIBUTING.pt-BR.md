# Como contribuir

[English](CONTRIBUTING.md)

Issues e pull requests são bem-vindos, principalmente relatos de jogos, headsets e firmwares testados,
também quando deu tudo certo. O que falta, e por onde começar com outro headset:
[docs/HEADSETS.pt-BR.md](docs/HEADSETS.pt-BR.md).

## Regras

- Tudo no repositório é escrito em inglês. Os textos da interface vão em `locales/*.json`, nos três idiomas. Os
  guias têm uma cópia `.pt-BR.md`; mude as duas.
- Nenhum arquivo da Sony, da Meta ou de jogos: nada de firmware, bibliotecas, SDKs, chaves, executáveis, dumps,
  arte ou logos. Nada de logs ou capturas.
- Nada sobre obter jogos ou firmware, contornar proteção contra cópia ou fazer jailbreak de um console.
- O código precisa ser compatível com GPL-3.0-or-later. Dê crédito ao que reaproveitar em
  [NOTICE.md](NOTICE.md). Nada de código só GPL-2.0.
- O núcleo não conhece jogo nenhum: sem IDs de título nem endereços de executável. Ajuste de um jogo vai no
  perfil.
- No console, confira todo retorno, limite toda espera e mantenha o jogo rodando quando a transmissão falhar.
- Diga no pull request o que você viu num console ou headset e o que só compilou ou testou no PC.

## Antes de um pull request

```sh
python3 tests/run.py
python3 tools/privacy_scan.py
```

Veja [docs/TESTS.md](docs/TESTS.md), [docs/BUILDING.md](docs/BUILDING.md) e [docs/tools/WORKBENCH.md](docs/tools/WORKBENCH.md) (em inglês),
que também roda o app do headset numa janela, sem nenhum aparelho.
