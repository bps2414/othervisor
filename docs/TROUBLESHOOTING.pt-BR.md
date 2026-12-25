# Problemas

[English](TROUBLESHOOTING.md)

Comece por `othervisor.py status --host ENDERECO_DO_PS5` e pelo teste da aba de conexão no painel do headset.

| O que aparece | O que tentar |
|---|---|
| Fica procurando o PS5 | Console ligado, homebrew rodando, o Othervisor abre na aba Mídia do PS5; os dois na mesma rede, que não seja a de convidados. Se o broadcast é bloqueado, informe o endereço do headset na página. |
| O headset pede aprovação | Escolha **Autorizar** na página do console. |
| O app não abre a rede | Outro app está usando a porta 9777 (por exemplo o app antigo, AnyVR). Feche ou remova, reinicie o headset. |
| A página não responde | O serviço não subiu: rode `install` de novo, ou reinicie o console e o homebrew. |
| O jogo diz que não há PS VR2 | Bibliotecas não carregadas: o `status` tem de mostrá-las como nossas, com as bibliotecas falsas globais do ShadowMount+ ligadas. Feche o jogo por completo e abra de novo. |
| Imagem preta | Os jogos carregam no escuro: o Horizon Call of the Mountain leva uns 45 segundos, e o app mostra uma poeira de luz e avisa que o jogo está carregando (**Enquanto o jogo carrega**, na aba Conforto do painel, pode deixar escuro). Passado um minuto, feche o jogo no PS5 e abra de novo. |
| Imagem parada, ou ainda preta | Desligue **Todos os recursos de vídeo** (em Avançado, na página) ou escolha Economia. |
| O jogo não abre | Use Recomendado em vez de Máximo; `extra_memory` tira memória do jogo. Se continuar, desinstale e abra uma issue. |
| Engasgos, atraso crescendo | A página e a aba Conexão dizem se a causa é a rede ou o jogo. Se for a rede: baixe o nível ou o `bitrate`, deixe **Ajustar à rede** ligado; PS5 no cabo; Quest em 5 GHz perto do roteador. Acima de uns 30 Mbit/s o atraso pode se acumular num Wi-Fi comum. |
| Chão alto ou baixo, mãos tortas | `height_cm` e `hand_angle`. |
| Visão saiu do centro | Segure Options (nos jogos que têm isso) ou o botão Meta. |
| Jogo híbrido fica na TV | `headset=always`, ou abra o Othervisor no headset antes do jogo. |
| O adb não vê o Quest | Modo desenvolvedor, cabo, e aceite a depuração USB dentro do headset. |
| Assinado com outra chave | `adb uninstall dev.othervisor.quest` e instale de novo. |

## Logs

- **Copiar relatório**, na página, junta o que um pedido de ajuda precisa, sem endereços da rede nem nomes dos headsets.
- A página mostra os logs do último jogo.
- `othervisor.py log --host ENDERECO_DO_PS5` baixa para `logs/`.
- `othervisor.py klog --host ENDERECO_DO_PS5` acompanha o log do kernel do console enquanto você repete o problema.
- `adb logcat -s Othervisor` mostra o lado do headset.
- **Marcar**, na aba Início do painel, escreve `MARK` e os últimos 30 segundos de números nos dois registros, e deixa fotos do
  jogo em `/data/othervisor` (`mark1.bin` a `mark3.bin`, e `over1.bin` a `over4.bin` para as camadas com as legendas e avisos dele).

Os outros logs podem ter endereços da sua rede: leia antes de publicar.
