# Problemas

[English](TROUBLESHOOTING.md)

Comece por `othervisor.py status --host ENDERECO_DO_PS5` e pelo teste da aba de conexão no painel do headset.

| O que aparece | O que tentar |
|---|---|
| Fica procurando o PS5 | Console ligado, homebrew rodando, o Othervisor abre na tela inicial do PS5; os dois na mesma rede, que não seja a de convidados. Se o broadcast é bloqueado, informe o endereço do headset na página. |
| O headset pede aprovação | Escolha **Permitir** na página do console. |
| O app não abre a rede | Outro app está usando a porta 9777 (por exemplo o app antigo, AnyVR). Feche ou remova, reinicie o headset. |
| A página não responde | O serviço não subiu: rode `install` de novo, ou reinicie o console e o homebrew. |
| O jogo diz que não há PS VR2 | Bibliotecas não carregadas: o `status` tem de mostrá-las como nossas, com as bibliotecas falsas globais do ShadowMount+ ligadas. Feche o jogo por completo e abra de novo. |
| Imagem preta ou parada | Espere o jogo carregar. Depois desligue a qualidade extra ou escolha Economia. Veja o log na página. |
| O jogo não abre | Use Recomendado em vez de Máximo; `extra_memory` tira memória do jogo. Se continuar, desinstale e abra uma issue. |
| Engasgos, atraso crescendo | Baixe o nível ou o `bitrate`; PS5 no cabo; Quest em 5 GHz perto do roteador. Acima de uns 30 Mbit/s o atraso pode se acumular num Wi-Fi comum. |
| Chão alto ou baixo, mãos tortas | `height_cm` e `hand_angle`. |
| Visão saiu do centro | Segure Options (nos jogos que têm isso) ou o botão Meta. |
| Jogo híbrido fica na TV | `headset=always`, ou abra o Othervisor no headset antes do jogo. |
| O adb não vê o Quest | Modo desenvolvedor, cabo, e aceite a depuração USB dentro do headset. |
| Assinado com outra chave | `adb uninstall dev.othervisor.quest` e instale de novo. |

## Logs

- A página mostra os logs do último jogo.
- `othervisor.py log --host ENDERECO_DO_PS5` baixa para `logs/`.
- `othervisor.py klog --host ENDERECO_DO_PS5` acompanha o log do kernel do console enquanto você repete o problema.
- `adb logcat -s Othervisor` mostra o lado do headset.

Os logs podem ter endereços da sua rede: leia antes de publicar.
